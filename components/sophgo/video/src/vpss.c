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
static APP_PARAM_VPSS_CFG_T g_stVpssCfg;
static APP_PARAM_VPSS_CFG_T *g_pstVpssCfg = &g_stVpssCfg;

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

bool video_vpss_grp_is_empty(uint32_t grp)
{
    if (grp >= CVI_MAX_VPSS_GRP) {
        return true;
    }
    const vpss_grp_runtime_t *rt = &g_rt.vpss[grp];
    if (rt->stage != VPSS_GRP_EMPTY || rt->ever_started) {
        return false;
    }
    for (VPSS_CHN c = 0; c < VPSS_MAX_PHY_CHN_NUM; c++) {
        if (rt->chn_stage[c] != VPSS_CHN_EMPTY || rt->buf_wrap_enabled[c]) {
            return false;
        }
    }
    return true;
}

bool video_vpss_is_empty(void)
{
    for (uint32_t g = 0; g < CVI_MAX_VPSS_GRP; g++) {
        if (!video_vpss_grp_is_empty(g)) {
            return false;
        }
    }
    return true;
}

static int vpss_teardown_grp_locked(VPSS_GRP VpssGrp)
{
    if (VpssGrp < 0 || VpssGrp >= CVI_MAX_VPSS_GRP) {
        return -EINVAL;
    }
    const APP_VPSS_GRP_CFG_T *cfg = &g_rt.snap.vpss.astVpssGrpCfg[VpssGrp];
    vpss_grp_runtime_t *rt = &g_rt.vpss[VpssGrp];
    VPSS_GRP hw_grp = cfg->VpssGrp;
    CVI_S32 s32Ret = CVI_SUCCESS;
    if (video_venc_blocks_vpss_grp(hw_grp)) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "VPSS grp(%d) teardown blocked by active VENC\n", hw_grp);
        return -EBUSY;
    }

    if (rt->stage == VPSS_GRP_BOUND) {
        s32Ret = CVI_SYS_UnBind((MMF_CHN_S *)&cfg->astChn[0], (MMF_CHN_S *)&cfg->astChn[1]);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_UnBind grp(%d) failed with %#x\n", hw_grp, s32Ret);
            return s32Ret;
        }
        rt->stage = VPSS_GRP_STARTED;
    }

    if (rt->stage == VPSS_GRP_STARTED) {
        s32Ret = CVI_VPSS_StopGrp(hw_grp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_StopGrp(%d) failed with %#x!\n", hw_grp, s32Ret);
            return s32Ret;
        }
        rt->stage = VPSS_GRP_STOPPED;
    }

    for (VPSS_CHN VpssChn = 0; VpssChn < VPSS_MAX_PHY_CHN_NUM; VpssChn++) {
        if (rt->chn_stage[VpssChn] == VPSS_CHN_VB_ATTACHED) {
            s32Ret = CVI_VPSS_DetachVbPool(hw_grp, VpssChn);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_DetachVbPool(%d,%d) failed with %#x!\n",
                                   hw_grp, VpssChn, s32Ret);
                return s32Ret;
            }
            rt->chn_stage[VpssChn] = VPSS_CHN_ENABLED;
        }
        if (rt->chn_stage[VpssChn] == VPSS_CHN_ENABLED ||
            (rt->chn_stage[VpssChn] == VPSS_CHN_EMPTY && rt->buf_wrap_enabled[VpssChn])) {
            if (rt->buf_wrap_enabled[VpssChn] && !rt->ever_started) {
                rt->chn_stage[VpssChn] = VPSS_CHN_SBM_UNRECLAIMED;
                APP_PROF_LOG_PRINT(LEVEL_ERROR,
                                   "VPSS grp(%d) chn(%d) online SBM never started; channel unreclaimed\n",
                                   hw_grp, VpssChn);
                return -EIO;
            }
            s32Ret = CVI_VPSS_DisableChn(hw_grp, VpssChn);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_DisableChn(%d,%d) failed with %#x!\n",
                                   hw_grp, VpssChn, s32Ret);
                return s32Ret;
            }
            rt->chn_stage[VpssChn] = VPSS_CHN_EMPTY;
            rt->buf_wrap_enabled[VpssChn] = false;
        }
        if (rt->chn_stage[VpssChn] == VPSS_CHN_SBM_UNRECLAIMED) {
            return -EIO;
        }
    }

    if (rt->stage >= VPSS_GRP_CREATED) {
        s32Ret = CVI_VPSS_DestroyGrp(hw_grp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_DestroyGrp(%d) failed with %#x!\n", hw_grp, s32Ret);
            return s32Ret;
        }
        rt->stage = VPSS_GRP_EMPTY;
        rt->ever_started = false;
    }

    return CVI_SUCCESS;
}

static int vpss_create_grp_locked(VPSS_GRP VpssGrp)
{
    if (VpssGrp < 0 || VpssGrp >= CVI_MAX_VPSS_GRP) {
        return -EINVAL;
    }
    CVI_S32 s32Ret = CVI_SUCCESS;
    CVI_BOOL bSBMEnable = g_rt.snap.sys.bSBMEnable;
    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_rt.snap.vpss.astVpssGrpCfg[VpssGrp];
    vpss_grp_runtime_t *rt = &g_rt.vpss[VpssGrp];

    if (!pstVpssGrpCfg->bEnable) {
        APP_PROF_LOG_PRINT(LEVEL_WARN, "VpssGrp(%d) not Enable!\n", VpssGrp);
        return CVI_SUCCESS;
    }

    if (!video_vpss_grp_is_empty(VpssGrp)) {
        return -EBUSY;
    }
    if (pstVpssGrpCfg->VpssGrp != VpssGrp) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "VpssGrp(%d) != slot(%d)\n", pstVpssGrpCfg->VpssGrp, VpssGrp);
        return -EINVAL;
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "GrpID=%d isEnable=%d\n", pstVpssGrpCfg->VpssGrp, pstVpssGrpCfg->bEnable);

    if ((s32Ret = CVI_VPSS_CreateGrp(pstVpssGrpCfg->VpssGrp, &pstVpssGrpCfg->stVpssGrpAttr)) != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_CreateGrp(grp:%d) failed with %d!\n", pstVpssGrpCfg->VpssGrp, s32Ret);
        return s32Ret;
    }
    rt->stage = VPSS_GRP_CREATED;

    if ((s32Ret = CVI_VPSS_ResetGrp(pstVpssGrpCfg->VpssGrp)) != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_ResetGrp(grp:%d) failed with %d!\n", pstVpssGrpCfg->VpssGrp, s32Ret);
        return s32Ret;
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
                return s32Ret;
            }

            if ((s32Ret = CVI_VPSS_SetChnCrop(pstVpssGrpCfg->VpssGrp, VpssChn, &pstVpssGrpCfg->stVpssChnCropInfo[VpssChn])) != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetChnCrop(%d) failed with %d\n", VpssChn, s32Ret);
                return s32Ret;
            }

            if ((bSBMEnable) && (VpssGrp == 0) && (VpssChn == 0)) {
                APP_PROF_LOG_PRINT(LEVEL_INFO, "CVI_VPSS_SetChnBufWrapAttr grp(%d) chn(%d) \n", VpssGrp, VpssChn);
                VPSS_CHN_BUF_WRAP_S stVpssChnBufWrap = {0};
                stVpssChnBufWrap.bEnable = CVI_TRUE;
                stVpssChnBufWrap.u32BufLine = 64;
                stVpssChnBufWrap.u32WrapBufferSize = 5;
                s32Ret = CVI_VPSS_SetChnBufWrapAttr(pstVpssGrpCfg->VpssGrp, VpssChn, &stVpssChnBufWrap);
                if (s32Ret != CVI_SUCCESS) {
                    APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_SetChnBufWrapAttr failed with %d\n", s32Ret);
                    return s32Ret;
                }
                rt->buf_wrap_enabled[VpssChn] = true;
            }

            if ((s32Ret = CVI_VPSS_EnableChn(pstVpssGrpCfg->VpssGrp, VpssChn)) != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_EnableChn(%d) failed with %d\n", VpssChn, s32Ret);
                return s32Ret;
            }

            rt->chn_stage[VpssChn] = VPSS_CHN_ENABLED;
            rt->stage = VPSS_GRP_CHNS_ENABLED;

            if (pstVpssGrpCfg->aAttachEn[VpssChn]) {
                if ((s32Ret = CVI_VPSS_AttachVbPool(pstVpssGrpCfg->VpssGrp, VpssChn, pstVpssGrpCfg->aAttachPool[VpssChn])) != CVI_SUCCESS) {
                    APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VPSS_AttachVbPool failed with %d\n", s32Ret);
                    return s32Ret;
                }
                rt->chn_stage[VpssChn] = VPSS_CHN_VB_ATTACHED;
            }
        }
    }

    s32Ret = CVI_VPSS_StartGrp(pstVpssGrpCfg->VpssGrp);
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "start vpss group failed. s32Ret: 0x%x !\n", s32Ret);
        return s32Ret;
    }

    rt->stage = VPSS_GRP_STARTED;
    rt->ever_started = true;

    return CVI_SUCCESS;
}

static int vpss_bind_grp_locked(VPSS_GRP VpssGrp)
{
    CVI_S32 s32Ret = CVI_SUCCESS;

    APP_VPSS_GRP_CFG_T *pstVpssGrpCfg = &g_rt.snap.vpss.astVpssGrpCfg[VpssGrp];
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
        g_rt.vpss[VpssGrp].stage = VPSS_GRP_BOUND;
    }

    return CVI_SUCCESS;
}

int video_vpss_teardown_locked(void)
{
    int first_err = CVI_SUCCESS;
    for (uint32_t g = 0; g < CVI_MAX_VPSS_GRP; g++) {
        int rc = vpss_teardown_grp_locked((VPSS_GRP)g);
        if (rc != CVI_SUCCESS && first_err == CVI_SUCCESS) {
            first_err = rc;
        }
    }
    return first_err;
}

int video_vpss_init_locked(void)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    uint32_t grp_cnt = g_rt.snap.vpss.u32GrpCnt;
    if (grp_cnt > CVI_MAX_VPSS_GRP) {
        grp_cnt = CVI_MAX_VPSS_GRP;
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "vpss init ------------------> start \n");

    for (CVI_U32 VpssGrp = 0; VpssGrp < grp_cnt; VpssGrp++) {
        s32Ret = vpss_create_grp_locked(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Create failed with 0x%x!\n", VpssGrp, s32Ret);
            return s32Ret;
        }
        s32Ret = vpss_bind_grp_locked(VpssGrp);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "Vpss grp(%d) Bind failed with 0x%x!\n", VpssGrp, s32Ret);
            return s32Ret;
        }
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "vpss init ------------------> end \n");

    return CVI_SUCCESS;
}

int app_ipcam_Vpss_DeInit(void)
{
    if (tls_in_video_cb) {
        return -EDEADLK;
    }
    pthread_mutex_lock(&g_rt_lock);
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VPSS_DEINIT);
    if (auth != 0) {
        pthread_mutex_unlock(&g_rt_lock);
        return auth;
    }
    int ret = video_vpss_teardown_locked();
    video_legacy_finish_locked(ret);
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}

int app_ipcam_Vpss_Init(void)
{
    if (tls_in_video_cb) {
        return -EDEADLK;
    }
    pthread_mutex_lock(&g_rt_lock);
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VPSS_INIT);
    if (auth != 0) {
        pthread_mutex_unlock(&g_rt_lock);
        return auth;
    }
    pthread_mutex_lock(&g_cfg_lock);
    g_rt.snap.sys  = *app_ipcam_Sys_Param_Get();
    g_rt.snap.vpss = *app_ipcam_Vpss_Param_Get();
    pthread_mutex_unlock(&g_cfg_lock);

    int ret = video_vpss_init_locked();
    if (ret != CVI_SUCCESS) {
        video_vpss_teardown_locked();
    }
    video_legacy_finish_locked(ret);
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}

