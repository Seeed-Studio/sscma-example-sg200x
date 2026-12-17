#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <pthread.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <stddef.h>

#include "app_ipcam_ll.h"


#define LL_DATA_CACHE_DEPTH_MAX     30

#define LL_INIT(N) ((N)->next = (N)->prev = (N))

#define LL_HEAD(H) struct llhead H = { &H, &H }

#define LL_ENTRY(P,T,N) ((T *)((char *)(P) - offsetof(T, N)))

#define LL_ADD(H, N) do {       \
    ((H)->next)->prev = (N);    \
    (N)->next = ((H)->next);    \
    (N)->prev = (H);            \
    (H)->next = (N);            \
} while (0)

#define LL_TAIL(H, N) do {      \
    ((H)->prev)->next = (N);    \
    (N)->prev = ((H)->prev);    \
    (N)->next = (H);            \
    (H)->prev = (N);            \
} while (0)

#define LL_DEL(N) do {                  \
    ((N)->next)->prev = ((N)->prev);    \
    ((N)->prev)->next = ((N)->next);    \
    LL_INIT(N);                         \
} while (0)

#define LL_EMPTY(N) ((N)->next == (N))

#define LL_FOREACH(H,N) for (N = (H)->next; N != (H); N = (N)->next)

#define LL_FOREACH_SAFE(H,N,T)  for (N = (H)->next, T = (N)->next; N != (H); N = (T), T = (N)->next)

#define LL_DATA_NODE_DEL(pNode) do {                \
    if (pNode != NULL) {                            \
        ((pNode)->next)->prev = ((pNode)->prev);    \
        ((pNode)->prev)->next = ((pNode)->next);    \
    }                                               \
} while(0)

#define container_of(ptr, type, member) ({          \
    const typeof(((type *)0)->member) *mptr = ptr;  \
    (type *)((char *)mptr-offsetof(type, member));  \
})

#define LINK_LIST_DATA_POP_FRONT(PopPoint, Head, member) ({             \
    if(Head->next == Head) {                                            \
        PopPoint = NULL;                                                \
    } else {                                                            \
        PopPoint = container_of(Head->next, typeof(*PopPoint), member); \
        LL_DATA_NODE_DEL(Head->next);                                   \
    }                                                                   \
})

#define LINK_LIST_DATA_PUSH_TAIL(H, N) do { \
    ((H)->prev)->next = (N);                \
    (N)->prev = ((H)->prev);                \
    (N)->next = (H);                        \
    (H)->prev = (N);                        \
} while (0)

int app_ipcam_LList_Data_Pop(void **pData, void *pArgs)
{
    APP_DATA_CTX_S *pstDataCtx = (APP_DATA_CTX_S *)pArgs;

    APP_LINK_LIST_S *pHeadLink = &pstDataCtx->stHead.link;
    APP_DATA_LL_S *pNodePop = NULL;

    // head must be read under the mutex: Push mutates it concurrently
    pthread_mutex_lock(&pstDataCtx->mutex);
    if (!LL_EMPTY(pHeadLink)) {
        LINK_LIST_DATA_POP_FRONT(pNodePop, pHeadLink, link);
        if(pNodePop) {
            pstDataCtx->LListDepth--;
        }
    }
    pthread_mutex_unlock(&pstDataCtx->mutex);

    if(pNodePop) {
        *pData = pNodePop->pData;
        free(pNodePop);
    } else {
        return -1;
    }

    return 0;
}

static bool llist_is_running(APP_DATA_CTX_S *pstDataCtx)
{
    bool running;
    pthread_mutex_lock(&pstDataCtx->mutex);
    running = pstDataCtx->bRunStatus;
    pthread_mutex_unlock(&pstDataCtx->mutex);
    return running;
}

int app_ipcam_LList_Data_Push(void *pData, void *pArgs)
{
    if (pData == NULL || pArgs == NULL) {
        printf("pData or pArgs is NULL!\n");
        return -1;
    }

    APP_DATA_CTX_S *pstDataCtx = (APP_DATA_CTX_S *)pArgs;
    APP_DATA_PARAM_S *pstDataParam = &pstDataCtx->stDataParam;
    APP_DATA_LL_S *pHead = &pstDataCtx->stHead;

    if (!llist_is_running(pstDataCtx)) {
        printf("Link List Cache Not Running Now!!\n");
        return -1;
    }

    APP_DATA_LL_S *pNewNode = NULL;
    pNewNode = (APP_DATA_LL_S *)malloc(sizeof(APP_DATA_LL_S));
    if(pNewNode == NULL) {
        printf("pNewNode malloc failed!\n");
        return -1;
    }

    pNewNode->pData = NULL;

    if (pstDataParam->fpDataSave(&pNewNode->pData, pData) != 0) {
        free(pNewNode);
        printf("data save failded!\n");
        return -1;
    }

    // read depth under the mutex: it is updated by Pop/Push on other threads
    bool bNeedDrop = false;
    int depth = 0;
    pthread_mutex_lock(&pstDataCtx->mutex);
    depth = pstDataCtx->LListDepth;
    bNeedDrop = (depth > LL_DATA_CACHE_DEPTH_MAX);
    pthread_mutex_unlock(&pstDataCtx->mutex);

    if (bNeedDrop) {
        void *pDataDrop = NULL;
        printf("LL cache is full and drop data. (LList depth:%d > Max:%d) \n", depth, LL_DATA_CACHE_DEPTH_MAX);
        if (app_ipcam_LList_Data_Pop(&pDataDrop, pArgs) != 0) {
            if (pNewNode->pData && pstDataParam->fpDataFree) {
                pstDataParam->fpDataFree(&pNewNode->pData);
            }
            free(pNewNode);
            printf("LL data drop failded!\n");
            return -1;
        }
        if(pDataDrop) {
            if(pstDataParam->fpDataFree) {
                pstDataParam->fpDataFree(&pDataDrop);
            }
            pDataDrop = NULL;
        }
    }

    pthread_mutex_lock(&pstDataCtx->mutex);
    if (!pstDataCtx->bRunStatus) {
        pthread_mutex_unlock(&pstDataCtx->mutex);
        if (pNewNode->pData && pstDataParam->fpDataFree) {
            pstDataParam->fpDataFree(&pNewNode->pData);
        }
        free(pNewNode);
        return -1;
    }
    APP_LINK_LIST_S *pHeadLink = &pHead->link;
    APP_LINK_LIST_S *pNodeLink = &pNewNode->link;

    LINK_LIST_DATA_PUSH_TAIL(pHeadLink, pNodeLink);

    pstDataCtx->LListDepth++;
    pthread_mutex_unlock(&pstDataCtx->mutex);

    return 0;

}

static void *Thread_LList_Data_Consume(void *pArgs)
{
    APP_DATA_CTX_S *pstDataCtx = (APP_DATA_CTX_S *)pArgs;
    APP_DATA_PARAM_S *pstDataParam = &pstDataCtx->stDataParam;
    
    void *pData = NULL;
    char TaskName[32] = {0};

    sprintf(TaskName, "DataConsume");
    prctl(PR_SET_NAME, TaskName, 0, 0, 0);
    while(llist_is_running(pstDataCtx)) {
        if(app_ipcam_LList_Data_Pop(&pData, pArgs) == 0) {
            if(pData != NULL) {
                if(pstDataParam->fpDataHandle) {
                    pstDataParam->fpDataHandle(pData, pArgs);
                }
                if(pstDataParam->fpDataFree) {
                    pstDataParam->fpDataFree(&pData);
                }
                pData = NULL;
            }
        } else {
            usleep(5*1000);
        }
    }

    return NULL;
}

int app_ipcam_LList_Data_Init(void **pCtx, void *pParam)
{
    if ((pCtx == NULL) || (pParam == NULL)) {
        printf("pCtx or pParam is NULL\n");
        return -1;
    }

    int s32Ret = 0;
    APP_DATA_PARAM_S *pDataParam = (APP_DATA_PARAM_S *)pParam;
    APP_DATA_CTX_S *pDataCtx = (APP_DATA_CTX_S *)malloc(sizeof(APP_DATA_CTX_S));
    if (pDataCtx == NULL) {
        printf("pDataCtx is NULL\n");
        return -1;
    }

    pDataCtx->stDataParam = *pDataParam;
    pDataCtx->LListDepth = 0;
    pthread_mutex_init(&pDataCtx->mutex, NULL);

    /* init link list head */
    LL_INIT(&pDataCtx->stHead.link);

    pDataCtx->bRunStatus = true;
    s32Ret = pthread_create(&pDataCtx->pthread_id,
                            NULL,
                            Thread_LList_Data_Consume,
                            (void *)pDataCtx);
    if (s32Ret != 0) {
        pthread_mutex_destroy(&pDataCtx->mutex);
        free(pDataCtx);
        return -EIO;
    }

    *pCtx = pDataCtx;

    return 0;
}

int app_ipcam_LList_Data_DeInit(void * *pCtx)
{
    if ((pCtx == NULL) || (*pCtx == NULL)) {
        printf("pCtx or *pCtx is NULL\n");
        return -1;
    }

    APP_DATA_CTX_S *pstDataCtx = *pCtx;
    APP_DATA_PARAM_S *pstDataParam = &pstDataCtx->stDataParam;

    void *pDataDrop = NULL;
    pthread_mutex_lock(&pstDataCtx->mutex);
    pstDataCtx->bRunStatus = false;
    pthread_mutex_unlock(&pstDataCtx->mutex);

    int rc = pthread_join(pstDataCtx->pthread_id, NULL);
    if (rc != 0) {
        return (rc > 0) ? -rc : rc;
    }

    while(app_ipcam_LList_Data_Pop(&pDataDrop, *pCtx) == 0) {
        if(pDataDrop) {
            if(pstDataParam->fpDataFree) {
                pstDataParam->fpDataFree(&pDataDrop);
            }
            pDataDrop = NULL;
        }
    }
    pstDataCtx->LListDepth = 0;
    pthread_mutex_destroy(&pstDataCtx->mutex);

    free(*pCtx);
    *pCtx = NULL;

    return 0;
}
