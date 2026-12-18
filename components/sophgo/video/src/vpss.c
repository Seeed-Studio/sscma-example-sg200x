#include "app_ipcam_paramparse.h"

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
static APP_PARAM_VPSS_CFG_T g_stVpssCfg;
static APP_PARAM_VPSS_CFG_T *g_pstVpssCfg = &g_stVpssCfg;
static CVI_BOOL g_abVpssDestroyPending[CVI_MAX_VPSS_GRP];

/**************************************************************************
 *                 E X T E R N A L    R E F E R E N C E S                 *
 **************************************************************************/

/**************************************************************************
 *               F U N C T I O N    D E C L A R A T I O N S               *
 **************************************************************************/

APP_PARAM_VPSS_CFG_T *app_ipcam_Vpss_Param_Get(void)
{
    return g_pstVpssCfg;
}

static int app_ipcam_Vpss_Destroy(VPSS_GRP VpssGrp)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    CVI_S32 s32FirstErr = CVI_SUCCESS;
    CVI_BOOL bChnRemaining = CVI_FALSE;

    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_pstVpssCfg->astVpssGrpCfg[VpssGrp];
    if (!pstVpssGrpCfg->bCreate) {
        if (VpssGrp >= 0 && VpssGrp < CVI_MAX_VPSS_GRP) {
            g_abVpssDestroyPending[VpssGrp] = CVI_FALSE;
        }
        APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) not create yet!\n", VpssGrp);
        return CVI_SUCCESS;
    }

    /* Disable enabled channels first and clear each flag on success. */
    for (VPSS_CHN VpssChn = 0; VpssChn < VPSS_MAX_PHY_CHN_NUM; VpssChn++) {
        if (pstVpssGrpCfg->abChnCreate[VpssChn]) {
            s32Ret = CVI_VPSS_DisableChn(VpssGrp, VpssChn);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_DisableChn(grp:%d chn:%d) failed with %#x!\n", VpssGrp, VpssChn, s32Ret);
                if (s32FirstErr == CVI_SUCCESS) s32FirstErr = s32Ret;
                bChnRemaining = CVI_TRUE;
            } else {
                pstVpssGrpCfg->abChnCreate[VpssChn] = CVI_FALSE;
            }
        }
    }

    /* Always attempt StopGrp even if DisableChn failed, and clear bStarted on success. */
    if (pstVpssGrpCfg->bStarted) {
        s32Ret = CVI_VPSS_StopGrp(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_StopGrp(grp:%d) failed with %#x!\n", VpssGrp, s32Ret);
            if (s32FirstErr == CVI_SUCCESS) s32FirstErr = s32Ret;
        } else {
            pstVpssGrpCfg->bStarted = CVI_FALSE;
        }
    }

    /* Never destroy a group while channels remain enabled or the group is still
     * started: doing so triggers kernel Oops in vpss_event_handler / _clean_chn_vb_jobs. */
    if (bChnRemaining || pstVpssGrpCfg->bStarted) {
        if (VpssGrp >= 0 && VpssGrp < CVI_MAX_VPSS_GRP) {
            g_abVpssDestroyPending[VpssGrp] = CVI_TRUE;
        }
        return s32FirstErr;
    }

    s32Ret = CVI_VPSS_DestroyGrp(VpssGrp);
    if (s32Ret != CVI_SUCCESS) {
        /* Keep bCreate so a later DeInit/Create retries the destroy. */
        if (VpssGrp >= 0 && VpssGrp < CVI_MAX_VPSS_GRP) {
            g_abVpssDestroyPending[VpssGrp] = CVI_TRUE;
        }
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_DestroyGrp(grp:%d) failed with %#x!\n", VpssGrp, s32Ret);
        return s32Ret;
    }

    pstVpssGrpCfg->bCreate = CVI_FALSE;
    if (VpssGrp >= 0 && VpssGrp < CVI_MAX_VPSS_GRP) {
        g_abVpssDestroyPending[VpssGrp] = CVI_FALSE;
    }

    return CVI_SUCCESS;
}

static int app_ipcam_Vpss_Create(VPSS_GRP VpssGrp)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    APP_PARAM_SYS_CFG_S *pstSysCfg = app_ipcam_Sys_Param_Get();
    CVI_BOOL bSBMEnable = pstSysCfg->bSBMEnable;

    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_pstVpssCfg->astVpssGrpCfg[VpssGrp];
    if (!pstVpssGrpCfg->bEnable) {
        APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) not Enable!\n", VpssGrp);
        return CVI_SUCCESS;
    }

    if (pstVpssGrpCfg->bCreate) {
        CVI_BOOL bPending = (VpssGrp >= 0 && VpssGrp < CVI_MAX_VPSS_GRP) ? g_abVpssDestroyPending[VpssGrp] : CVI_FALSE;
        CVI_BOOL bReady = pstVpssGrpCfg->bStarted && !bPending;
        for (VPSS_CHN VpssChn = 0; bReady && VpssChn < VPSS_MAX_PHY_CHN_NUM; VpssChn++) {
            if (pstVpssGrpCfg->abChnEnable[VpssChn] && !pstVpssGrpCfg->abChnCreate[VpssChn]) {
                bReady = CVI_FALSE;
            }
        }
        if (bReady) {
            APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) have been created!\n", VpssGrp);
            return CVI_SUCCESS;
        }
        /* Left over from a failed start or partial teardown: retry destroy
         * instead of reporting a stopped/partially torn-down group as ready. */
        if ((s32Ret = app_ipcam_Vpss_Destroy(VpssGrp)) != CVI_SUCCESS) {
            return s32Ret;
        }
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "GrpID=%d isEnable=%d\n", pstVpssGrpCfg->VpssGrp, pstVpssGrpCfg->bEnable);

    if ((s32Ret = CVI_VPSS_CreateGrp(pstVpssGrpCfg->VpssGrp, &pstVpssGrpCfg->stVpssGrpAttr)) != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_CreateGrp(grp:%d) failed with %d!\n", pstVpssGrpCfg->VpssGrp, s32Ret);
        return s32Ret;
    }
    /* From here on the group exists in the driver: any failure must destroy it. */
    pstVpssGrpCfg->bCreate = CVI_TRUE;

    if ((s32Ret = CVI_VPSS_ResetGrp(pstVpssGrpCfg->VpssGrp)) != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_ResetGrp(grp:%d) failed with %d!\n", pstVpssGrpCfg->VpssGrp, s32Ret);
        goto VPSS_EXIT;
    }

    // Vpss Group not support crop if online
    // APP_PARAM_SYS_CFG_S *pstSysCfg = app_ipcam_Sys_Param_Get();
    // VI_VPSS_MODE_E vi_vpss_mode = pstSysCfg->stVIVPSSMode.aenMode[0];
    // if (vi_vpss_mode == VI_OFFLINE_VPSS_OFFLINE || vi_vpss_mode == VI_ONLINE_VPSS_OFFLINE) {
    //     if (CVI_VPSS_SetGrpCrop(pstVpssGrpCfg->VpssGrp, &pstVpssGrpCfg->stVpssGrpCropInfo) != CVI_SUCCESS) {
    //         APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetGrpCrop failed with %d\n", s32Ret);
    //         goto VPSS_EXIT;
    //     }
    // }

    for (VPSS_CHN VpssChn = 0; VpssChn < VPSS_MAX_PHY_CHN_NUM; VpssChn++) {
        APP_PROF_LOG_PRINT(LEVEL_INFO, "\tChnID=%d isEnable=%d\n", VpssChn, pstVpssGrpCfg->abChnEnable[VpssChn]);
        if (pstVpssGrpCfg->abChnEnable[VpssChn]) {

            if ((s32Ret = CVI_VPSS_SetChnAttr(pstVpssGrpCfg->VpssGrp, VpssChn, &pstVpssGrpCfg->astVpssChnAttr[VpssChn])) != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetChnAttr(%d) failed with %d\n", VpssChn, s32Ret);
                goto VPSS_EXIT;
            }

            if ((s32Ret = CVI_VPSS_SetChnCrop(pstVpssGrpCfg->VpssGrp, VpssChn, &pstVpssGrpCfg->stVpssChnCropInfo[VpssChn])) != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetChnCrop(%d) failed with %d\n", VpssChn, s32Ret);
                goto VPSS_EXIT;
            }

            if ((bSBMEnable) && (VpssGrp == 0) && (VpssChn == 0)) {
                APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_VPSS_SetChnBufWrapAttr grp(%d) chn(%d) \n", VpssGrp, VpssChn);
                VPSS_CHN_BUF_WRAP_S stVpssChnBufWrap = {0};
                stVpssChnBufWrap.bEnable = CVI_TRUE;
                stVpssChnBufWrap.u32BufLine = 64;
                stVpssChnBufWrap.u32WrapBufferSize = 5;
                s32Ret = CVI_VPSS_SetChnBufWrapAttr(0, 0, &stVpssChnBufWrap);
                if (s32Ret != CVI_SUCCESS) {
                    APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetChnBufWrapAttr failed with %d\n", s32Ret);
                    goto VPSS_EXIT;
                }
            }

            if ((s32Ret = CVI_VPSS_EnableChn(pstVpssGrpCfg->VpssGrp, VpssChn)) != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_EnableChn(%d) failed with %d\n", VpssChn, s32Ret);
                goto VPSS_EXIT;
            }

            pstVpssGrpCfg->abChnCreate[VpssChn] = CVI_TRUE;

            if (pstVpssGrpCfg->aAttachEn[VpssChn]) {
                if ((s32Ret = CVI_VPSS_AttachVbPool(pstVpssGrpCfg->VpssGrp, VpssChn, pstVpssGrpCfg->aAttachPool[VpssChn])) != CVI_SUCCESS) {
                    APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_AttachVbPool failed with %d\n", s32Ret);
                    goto VPSS_EXIT;
                }
            }
        }
    }

    s32Ret = CVI_VPSS_StartGrp(pstVpssGrpCfg->VpssGrp);
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "start vpss group failed. s32Ret: 0x%x !\n", s32Ret);
        goto VPSS_EXIT;
    }
    pstVpssGrpCfg->bStarted = CVI_TRUE;

    return CVI_SUCCESS;

VPSS_EXIT:
    /* Undo only this group; the caller unwinds VI and SYS. */
    app_ipcam_Vpss_Destroy(VpssGrp);

    return s32Ret;

}

static int app_ipcam_Vpss_Unbind(VPSS_GRP VpssGrp)
{
    CVI_S32 s32Ret = CVI_SUCCESS;

    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_pstVpssCfg->astVpssGrpCfg[VpssGrp];
    if (!pstVpssGrpCfg->bEnable) {
        APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) not Enable!\n", VpssGrp);
        return CVI_SUCCESS;
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "VpssGrp=%d bindMode:%d\n", VpssGrp, pstVpssGrpCfg->bBindMode);
    
    if (pstVpssGrpCfg->bBound) {
        s32Ret = CVI_SYS_UnBind(&pstVpssGrpCfg->astChn[0], &pstVpssGrpCfg->astChn[1]);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_UnBind failed with %#x\n", s32Ret);
            return s32Ret;
        }
        pstVpssGrpCfg->bBound = CVI_FALSE;
    }

    return CVI_SUCCESS;
}

static int app_ipcam_Vpss_Bind(VPSS_GRP VpssGrp)
{
    CVI_S32 s32Ret = CVI_SUCCESS;

    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_pstVpssCfg->astVpssGrpCfg[VpssGrp];
    if (!pstVpssGrpCfg->bEnable) {
        APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) not Enable!\n", VpssGrp);
        return CVI_SUCCESS;
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "GrpID=%d isEnable=%d\n", pstVpssGrpCfg->VpssGrp, pstVpssGrpCfg->bEnable);

    if (pstVpssGrpCfg->bBindMode) {
        s32Ret = CVI_SYS_Bind(&pstVpssGrpCfg->astChn[0], &pstVpssGrpCfg->astChn[1]);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_Bind failed with %#x\n", s32Ret);
            return s32Ret;
        }
        pstVpssGrpCfg->bBound = CVI_TRUE;
    }

    return CVI_SUCCESS;
}

int app_ipcam_Vpss_DeInit(void)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    CVI_S32 s32FirstErr = CVI_SUCCESS;

    /* An unbind failure must not skip the destroy, and one group failing must
     * not skip the others. */
    for (CVI_U32 VpssGrp = 0; VpssGrp < g_pstVpssCfg->u32GrpCnt; VpssGrp++) {
        s32Ret = app_ipcam_Vpss_Unbind(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Unbind failed with 0x%x!\n", VpssGrp, s32Ret);
            if (s32FirstErr == CVI_SUCCESS) s32FirstErr = s32Ret;
        }

        s32Ret = app_ipcam_Vpss_Destroy(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Destroy failed with 0x%x!\n", VpssGrp, s32Ret);
            if (s32FirstErr == CVI_SUCCESS) s32FirstErr = s32Ret;
        }
    }

    return s32FirstErr;
}

int app_ipcam_Vpss_Init(void)
{
    CVI_S32 s32Ret = CVI_SUCCESS;

    APP_PROF_LOG_PRINT(LEVEL_INFO, "vpss init ------------------> start \n");

    for (CVI_U32 VpssGrp = 0; VpssGrp < g_pstVpssCfg->u32GrpCnt; VpssGrp++) {
        s32Ret = app_ipcam_Vpss_Create(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Create failed with 0x%x!\n", VpssGrp, s32Ret);
            return s32Ret;
        }
        s32Ret = app_ipcam_Vpss_Bind(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Bind failed with 0x%x!\n", VpssGrp, s32Ret);
            return s32Ret;
        }
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "vpss init ------------------> end \n");

    return CVI_SUCCESS;
}

