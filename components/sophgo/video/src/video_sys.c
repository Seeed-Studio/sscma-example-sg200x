#include <string.h>
#include "cvi_vb.h"
#include "cvi_buffer.h"

#include "video_internal.h"

/**************************************************************************
 *                              M A C R O S                               *
 **************************************************************************/

/**************************************************************************
 *                           C O N S T A N T S                            *
 **************************************************************************/

/**************************************************************************
 *                          D A T A    T Y P E S                          *
 **************************************************************************/

/**************************************************************************
 *                         G L O B A L    D A T A                         *
 **************************************************************************/
APP_PARAM_SYS_CFG_S g_stSysAttrCfg, *g_pstSysAttrCfg = &g_stSysAttrCfg;

/**************************************************************************
 *                 E X T E R N A L    R E F E R E N C E S                 *
 **************************************************************************/

/**************************************************************************
 *               F U N C T I O N    D E C L A R A T I O N S               *
 **************************************************************************/
APP_PARAM_SYS_CFG_S *app_ipcam_Sys_Param_Get(void)
{
    return g_pstSysAttrCfg;
}

bool video_sys_is_empty(void)
{
    return g_rt.sys.stage == SYS_EMPTY &&
           !g_rt.sys.sys_init_uncertain &&
           !g_rt.sys.sys_exit_uncertain &&
           !g_rt.sys.vb_exit_uncertain;
}

static int COMM_SYS_Init(VB_CONFIG_S *pstVbConfig)
{
    CVI_S32 s32Ret = CVI_FAILURE;

    if (pstVbConfig == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "input parameter is null, it is invaild!\n");
        return APP_IPCAM_ERR_FAILURE;
    }

    s32Ret = CVI_VB_SetConfig(pstVbConfig);
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_VB_SetConf failed!\n");
        return s32Ret;
    }
    g_rt.sys.stage = SYS_VB_CONFIGURED;

    s32Ret = CVI_VB_Init();
    g_rt.sys.stage = SYS_VB_INITED; /* cvi_vb.c sets vb_inited before ioctl; must attempt VB_Exit */
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_VB_Init failed!\n");
        return s32Ret;
    }

    video_isp_register_thermal_cb();

    s32Ret = CVI_SYS_Init();
    g_rt.sys.stage = SYS_SYS_INITED; /* cvi_sys.c may open fds before _SYS_MMAP fails */
    if (s32Ret != CVI_SUCCESS) {
        g_rt.sys.sys_init_uncertain = true; /* devm_fd may remain open while devm_cached_fd < 0 */
        APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_SYS_Init failed!\n");
        return s32Ret;
    }

    #ifdef FAST_BOOT_ENABLE
    s32Ret = CVI_EFUSE_EnableFastBoot();
    if (s32Ret < 0) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_EFUSE_EnableFastBoot failed with %#x\n", s32Ret);
        return CVI_FAILURE;
    }

    s32Ret = CVI_EFUSE_IsFastBootEnabled();
    if (s32Ret < 0) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_EFUSE_IsFastBootEnabled failed with %#x\n", s32Ret);
        return CVI_FAILURE;
    }

    CVI_TRACE_LOG(CVI_DBG_INFO, "cv182x enable fastboot done\n");
    #endif

    return CVI_SUCCESS;
}

static uint32_t get_frame_size(
        uint32_t w, 
        uint32_t h, 
        PIXEL_FORMAT_E fmt,
        DATA_BITWIDTH_E enBitWidth,
        COMPRESS_MODE_E enCmpMode) 
{
    // try rotate and non-rotate, choose the larger one

    uint32_t size_w_h = COMMON_GetPicBufferSize(w, h, fmt,
                            enBitWidth, enCmpMode, DEFAULT_ALIGN);

    #if 0
    uint32_t size_h_w = COMMON_GetPicBufferSize(h, w, fmt,
        enBitWidth, enCmpMode, DEFAULT_ALIGN);
    return (size_w_h > size_h_w) ? size_w_h : size_h_w;
    #else
    return size_w_h;
    #endif
}

int video_sys_teardown_locked(void)
{
    if (!video_venc_is_empty() || !video_vpss_is_empty() ||
        !video_vi_isp_is_empty() || g_rt.vi.vi_open) {
        return -EBUSY;
    }
    if (g_rt.sys.vb_exit_uncertain) {
        return -EIO;
    }
    if (g_rt.sys.stage >= SYS_SYS_INITED || g_rt.sys.sys_exit_uncertain) {
        CVI_S32 rc = CVI_SYS_Exit();
        if (rc != CVI_SUCCESS) {
            g_rt.sys.sys_exit_uncertain = true;
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_Exit failed with %#x\n", rc);
            return rc;
        }
        g_rt.sys.sys_exit_uncertain = false;
        g_rt.sys.stage = SYS_VB_INITED;
    }
    if (g_rt.sys.stage >= SYS_VB_INITED) {
        CVI_S32 rc = CVI_VB_Exit();
        if (rc != CVI_SUCCESS) {
            g_rt.sys.vb_exit_uncertain = true;
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VB_Exit failed with %#x\n", rc);
            return rc;
        }
        g_rt.sys.vb_exit_uncertain = false;
    }
    g_rt.sys.stage = SYS_EMPTY;
    if (g_rt.sys.sys_init_uncertain) {
        return -EIO;
    }
    return CVI_SUCCESS;
}

int app_ipcam_Sys_DeInit(void)
{
    if (tls_in_video_cb) return -EDEADLK;
    pthread_mutex_lock(&g_rt_lock);
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_SYS_DEINIT);
    if (auth != 0) {
        pthread_mutex_unlock(&g_rt_lock);
        return auth;
    }
    int ret = video_sys_teardown_locked();
    video_legacy_finish_locked(ret);
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}

int video_sys_init_locked(void)
{
    APP_PROF_LOG_PRINT(LEVEL_INFO, "system init ------------------> start \n");

    if (!video_sys_is_empty()) {
        return -EBUSY;
    }

    int ret = CVI_SUCCESS;
    const APP_PARAM_SYS_CFG_S *pattr = &g_rt.snap.sys;

    ret = CVI_VI_SetDevNum(g_rt.snap.vi.u32WorkSnsCnt);
    if (ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_SetDevNum_%d failed with %#x\n", g_rt.snap.vi.u32WorkSnsCnt, ret);
        return ret;
    }
    g_rt.sys.stage = SYS_DEV_NUM_SET;

    //struct sigaction sa;
    //memset(&sa, 0, sizeof(struct sigaction));
    //sigemptyset(&sa.sa_mask);
    //sa.sa_sigaction = _SYS_HandleSig;
    //sa.sa_flags = SA_SIGINFO|SA_RESETHAND;    // Reset signal handler to system default after signal triggered
    //sigaction(SIGINT, &sa, NULL);
    //sigaction(SIGTERM, &sa, NULL);

    VB_CONFIG_S      stVbConf;
    memset(&stVbConf, 0, sizeof(VB_CONFIG_S));

    uint32_t pool_cnt = pattr->vb_pool_num;
    if (pool_cnt > APP_IPCAM_VB_POOL_MAX_NUM) pool_cnt = APP_IPCAM_VB_POOL_MAX_NUM;
    if (pool_cnt > VB_MAX_COMM_POOLS) pool_cnt = VB_MAX_COMM_POOLS;
    for (unsigned i = 0; i < pool_cnt; i++) {
        uint32_t blk_size = get_frame_size(
                    pattr->vb_pool[i].width,
                    pattr->vb_pool[i].height,
                    pattr->vb_pool[i].fmt,
                    pattr->vb_pool[i].enBitWidth,
                    pattr->vb_pool[i].enCmpMode);

        uint32_t blk_num = pattr->vb_pool[i].vb_blk_num;

        stVbConf.astCommPool[i].u32BlkSize    = blk_size;
        stVbConf.astCommPool[i].u32BlkCnt     = blk_num;
        stVbConf.astCommPool[i].enRemapMode   = VB_REMAP_MODE_CACHED;

        stVbConf.u32MaxPoolCnt++;
        APP_PROF_LOG_PRINT(LEVEL_INFO, "VB pool[%d] BlkSize %d BlkCnt %d\n", i, blk_size, blk_num);
    }

    CVI_S32 rc = COMM_SYS_Init(&stVbConf);
    if (rc != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "COMM_SYS_Init fail, rc = %#x\n", rc);
        return rc;
    }

    rc = CVI_SYS_SetVIVPSSMode(&pattr->stVIVPSSMode);
    if (rc != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_SYS_SetVIVPSSMode failed with %#x\n", rc);
        return rc;
    }
    g_rt.sys.stage = SYS_VIVPSS_SET;

    rc = CVI_SYS_SetVPSSModeEx(&pattr->stVPSSMode);
    if (rc != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_SYS_SetVPSSModeEx failed with %#x\n", rc);
        return rc;
    }
    g_rt.sys.stage = SYS_READY;

    APP_PROF_LOG_PRINT(LEVEL_INFO, "system init ------------------> done \n");
    return CVI_SUCCESS;
}

int app_ipcam_Sys_Init(void)
{
    if (tls_in_video_cb) return -EDEADLK;
    pthread_mutex_lock(&g_rt_lock);
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_SYS_INIT);
    if (auth != 0) {
        pthread_mutex_unlock(&g_rt_lock);
        return auth;
    }
    pthread_mutex_lock(&g_cfg_lock);
    g_rt.snap.sys = *app_ipcam_Sys_Param_Get();
    g_rt.snap.vi  = *app_ipcam_Vi_Param_Get();
    pthread_mutex_unlock(&g_cfg_lock);

    int ret = video_sys_init_locked();
    if (ret != CVI_SUCCESS) {
        video_sys_teardown_locked();
    }
    video_legacy_finish_locked(ret);
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}
