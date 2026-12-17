#include "video_internal.h"

// SYS - vb_pool
static const APP_PARAM_VB_CFG_S vbpool = {
    .bEnable    = 0,
    .width      = 1,  // 1920,
    .height     = 1,  // 1080,
    .fmt        = PIXEL_FORMAT_NV21,
    .enBitWidth = DATA_BITWIDTH_8,
    .enCmpMode  = COMPRESS_MODE_NONE,
    .vb_blk_num = 4,
};

// VI
static const APP_PARAM_SNS_CFG_T sns_cfg_ov5647 = {
    .s32SnsId     = 0,
    .enSnsType    = SENSOR_OV_OV5647,
    .s32Framerate = 30,
    .s32BusId     = 2,
    .s32I2cAddr   = 0x36,
    .MipiDev      = 0,
    .as16LaneId   = {2, 0, 3, -1, -1},
    .as8PNSwap    = {0, 0, 0, 0, 0},
    .bMclkEn      = 1,
    .u8Mclk       = 0,
    .u8Orien      = ISP_SNS_MIRROR,
    .bHwSync      = 0,
    .u8UseDualSns = 0,
};

static const APP_PARAM_SNS_CFG_T sns_cfg_sc530ai = {
    .s32SnsId     = 0,
    .enSnsType    = SENSOR_SMS_SC530AI_2L,
    .s32Framerate = 30,
    .s32BusId     = 2,
    .s32I2cAddr   = 0x30,
    .MipiDev      = 0,
    .as16LaneId   = {2, 0, 3, -1, -1},
    .as8PNSwap    = {0, 0, 0, 0, 0},
    .bMclkEn      = 1,
    .u8Mclk       = 0,
    .u8Orien      = ISP_SNS_MIRROR_FLIP,
    .bHwSync      = 0,
    .u8UseDualSns = 0,
};

static const APP_PARAM_SNS_CFG_T sns_cfg_gc2053 = {
    .s32SnsId     = 0,
    .enSnsType    = SENSOR_GCORE_GC2053,
    .s32Framerate = 30,
    .s32BusId     = 2,
    .s32I2cAddr   = 0x3f,
    .MipiDev      = 0,
    .as16LaneId   = {2, 0, 3, -1, -1},
    .as8PNSwap    = {0, 0, 0, 0, 0},
    .bMclkEn      = 1,
    .u8Mclk       = 0,
    .u8Orien      = ISP_SNS_NORMAL,
    .bHwSync      = 0,
    .u8UseDualSns = 0,
};


static const APP_PARAM_DEV_CFG_T dev_cfg = {
    .ViDev     = 0,
    .enWDRMode = WDR_MODE_NONE,
};

static const APP_PARAM_PIPE_CFG_T pipe_cfg = {
    .aPipe          = {0, -1, -1, -1},
    .enMastPipeMode = VI_OFFLINE_VPSS_OFFLINE,
};

static const APP_PARAM_CHN_CFG_T chn_cfg = {
    .s32ChnId       = 0,
    .u32Width       = 1920,
    .u32Height      = 1080,
    .f32Fps         = -1,
    .enPixFormat    = PIXEL_FORMAT_NV21,
    .enDynamicRange = DYNAMIC_RANGE_SDR8,
    .enVideoFormat  = VIDEO_FORMAT_LINEAR,
    .enCompressMode = COMPRESS_MODE_TILE,
};

// VPSS
static const VPSS_CHN_ATTR_S chn_attr = {
    .u32Width      = 1920,
    .u32Height     = 1080,
    .enVideoFormat = VIDEO_FORMAT_LINEAR,
    .enPixelFormat = PIXEL_FORMAT_NV21,
    .stFrameRate =
        {
            .s32SrcFrameRate = -1,
            .s32DstFrameRate = -1,
        },
    .bMirror  = 0,
    .bFlip    = 0,
    .u32Depth = 3,
    .stAspectRatio =
        {
            .enMode         = ASPECT_RATIO_AUTO,
            .bEnableBgColor = 1,
            .u32BgColor     = 0x727272,
        },
};

static const VPSS_GRP_ATTR_S grp_attr = {
    .u32MaxW       = 1920,
    .u32MaxH       = 1080,
    .enPixelFormat = PIXEL_FORMAT_NV21,
    .stFrameRate =
        {
            .s32SrcFrameRate = -1,
            .s32DstFrameRate = -1,
        },
    .u8VpssDev = 1,
};

static const APP_VPSS_GRP_CFG_T vpss_grp = {
    .VpssGrp   = 0,
    .bEnable   = 1,
    .bBindMode = 0,
    .stVpssGrpCropInfo =
        {
            .bEnable = 0,
        },
};

// VENC - H264
static const APP_GOP_PARAM_U h264_stNormalP = {
    .stNormalP.s32IPQpDelta = 2,
};

static const APP_RC_PARAM_S h264_stRcParam = {
    .s32FirstFrameStartQp = 35,
    .s32InitialDelay      = 1000,
    .u32ThrdLv            = 2,
    .s32ChangePos         = 75,
    .u32MinIprop          = 1,
    .u32MaxIprop          = 10,
    .s32MaxReEncodeTimes  = 0,
    .s32MinStillPercent   = 10,
    .u32MaxStillQP        = 38,
    .u32MinStillPSNR      = 0,
    .u32MaxQp             = 35,
    .u32MinQp             = 20,
    .u32MaxIQp            = 35,
    .u32MinIQp            = 20,
    .u32MotionSensitivity = 24,
    .s32AvbrFrmLostOpen   = 0,
    .s32AvbrFrmGap        = 1,
    .s32AvbrPureStillThr  = 4,
};

static const APP_VENC_CHN_CFG_S venc_h264 = {
    .bEnable          = 0,
    .enType           = PT_H264,
    .u32Duration      = 75,
    .u32Width         = 1920,
    .u32Height        = 1080,
    .u32SrcFrameRate  = -1,
    .u32DstFrameRate  = -1,
    .u32BitRate       = 1000,
    .u32MaxBitRate    = 1000,
    .u32StreamBufSize = (512 << 10),
    .VpssGrp          = 0,
    .VpssChn          = 0,
    .u32Profile       = 0,
    .bSingleCore      = 0,
    .u32Gop           = 50,
    .u32IQp           = 38,
    .u32PQp           = 38,
    .statTime         = 2,
    // pump mode (venc thread pulls VPSS frames) instead of the hardware bind:
    // the bind path deadlocks the whole pipeline at 5MP-class loads on this
    // BSP, while the pump path is proven to work (the JPEG channel uses it)
    .enBindMode       = VENC_BIND_DISABLE,
    .astChn[0] =
        {
            // src
            .enModId  = CVI_ID_VPSS,
            .s32DevId = 0,
            .s32ChnId = 0,
        },
    .astChn[1] =
        {
            // dst
            .enModId  = CVI_ID_VENC,
            .s32DevId = 0,
            .s32ChnId = 0,
        },
    .enGopMode  = VENC_GOPMODE_NORMALP,
    .unGopParam = h264_stNormalP,
    .enRcMode   = VENC_RC_MODE_H264CBR,
    .stRcParam  = h264_stRcParam,
};

// VENC - H265
static const APP_GOP_PARAM_U h265_stNormalP = {
    .stNormalP.s32IPQpDelta = 2,
};

static const APP_RC_PARAM_S h265_stRcParam = {
    .s32FirstFrameStartQp = 35,
    .s32InitialDelay      = 1000,
    .u32ThrdLv            = 2,
    .s32ChangePos         = 75,
    .u32MinIprop          = 1,
    .u32MaxIprop          = 100,
    .s32MaxReEncodeTimes  = 0,
    .s32MinStillPercent   = 10,
    .u32MaxStillQP        = 33,
    .u32MinStillPSNR      = 0,
    .u32MaxQp             = 35,
    .u32MinQp             = 20,
    .u32MaxIQp            = 35,
    .u32MinIQp            = 20,
    .u32MotionSensitivity = 24,
    .s32AvbrFrmLostOpen   = 0,
    .s32AvbrFrmGap        = 1,
    .s32AvbrPureStillThr  = 4,
};

static const APP_VENC_CHN_CFG_S venc_h265 = {
    .bEnable          = 0,
    .enType           = PT_H265,
    .u32Duration      = 75,
    .u32Width         = 1920,
    .u32Height        = 1080,
    .u32SrcFrameRate  = -1,
    .u32DstFrameRate  = -1,
    .u32BitRate       = 3000,
    .u32MaxBitRate    = 3000,
    .u32StreamBufSize = (1024 << 10),
    .VpssGrp          = 0,
    .VpssChn          = 0,
    .u32Profile       = 0,
    .bSingleCore      = 0,
    .u32Gop           = 50,
    .u32IQp           = 38,
    .u32PQp           = 38,
    .statTime         = 2,
    .enBindMode       = VENC_BIND_VPSS,
    .astChn[0] =
        {
            // src
            .enModId  = CVI_ID_VPSS,
            .s32DevId = 0,
            .s32ChnId = 0,
        },
    .astChn[1] =
        {
            // dst
            .enModId  = CVI_ID_VENC,
            .s32DevId = 0,
            .s32ChnId = 0,
        },
    .enGopMode  = VENC_GOPMODE_NORMALP,
    .unGopParam = h265_stNormalP,
    .enRcMode   = VENC_RC_MODE_H265CBR,
    .stRcParam  = h265_stRcParam,
};

static const APP_VENC_CHN_CFG_S venc_jpeg = {
    .bEnable     = 0,
    .enType      = PT_JPEG,
    .u32Duration = 0,
    .u32Width    = 1920,
    .u32Height   = 1080,
    .VpssGrp     = 0,
    .VpssChn     = 0,
    .stJpegCodecParam =
        {
            .quality   = 60,
            .MCUPerECS = 0,
        },
    .enBindMode       = VENC_BIND_DISABLE,
    .enRcMode         = VENC_RC_MODE_MJPEGCBR,
    .u32StreamBufSize = (512 << 10),
};

static const APP_VENC_ROI_CFG_S roi_cfg = {0};

static APP_RES_MODE_E s_resMode = APP_RES_MODE_DEFAULT;

static void apply_venc_res_mode_on(APP_VENC_CHN_CFG_S* pvchn, APP_RES_MODE_E res_mode) {
    if (res_mode != APP_RES_MODE_MAX) {
        return;
    }
    // 5MP-class streams need more headroom than the 1080p defaults
    if (pvchn->enType == PT_H264 || pvchn->enType == PT_H265) {
        pvchn->u32BitRate       = 4096;
        pvchn->u32MaxBitRate    = 4096;
        pvchn->u32StreamBufSize = (1024 << 10);
    } else if (pvchn->enType == PT_JPEG) {
        pvchn->u32StreamBufSize = (2048 << 10);
    }
}

int video_param_set_venc_type_on(APP_PARAM_VENC_CTX_S* venc, int ch, PAYLOAD_TYPE_E enType, APP_RES_MODE_E res_mode) {
    if (venc == NULL || ch < 0 || ch >= venc->s32VencChnCnt) {
        return -1;
    }

    APP_VENC_CHN_CFG_S* pvchn = &venc->astVencChnCfg[ch];
    if (enType == PT_H264) {
        *pvchn            = venc_h264;
        pvchn->enGopMode  = VENC_GOPMODE_NORMALP;
        pvchn->unGopParam = h264_stNormalP;
        pvchn->enRcMode   = VENC_RC_MODE_H264CBR;
        pvchn->stRcParam  = h264_stRcParam;
    } else if (enType == PT_H265) {
        *pvchn            = venc_h265;
        pvchn->enGopMode  = VENC_GOPMODE_NORMALP;
        pvchn->unGopParam = h265_stNormalP;
        pvchn->enRcMode   = VENC_RC_MODE_H265CBR;
        pvchn->stRcParam  = h265_stRcParam;
    } else if (enType == PT_JPEG) {
        *pvchn = venc_jpeg;
    }
    pvchn->VencChn            = ch;
    pvchn->VpssGrp            = 0;
    pvchn->VpssChn            = ch;
    pvchn->astChn[0].enModId  = CVI_ID_VPSS;
    pvchn->astChn[0].s32DevId = 0;  // src
    pvchn->astChn[0].s32ChnId = ch;
    pvchn->astChn[1].enModId  = CVI_ID_VENC;
    pvchn->astChn[1].s32DevId = 0;  // dst
    pvchn->astChn[1].s32ChnId = ch;
    apply_venc_res_mode_on(pvchn, res_mode);

    return CVI_SUCCESS;
}

int app_ipcam_Param_setVencChnType(int ch, PAYLOAD_TYPE_E enType) {
    if (tls_in_video_cb) return -EDEADLK;
    pthread_mutex_lock(&g_rt_lock);
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        pthread_mutex_unlock(&g_rt_lock);
        return -EPERM;
    }
    pthread_mutex_lock(&g_cfg_lock);
    int ret = video_param_set_venc_type_on(app_ipcam_Venc_Param_Get(), ch, enType, s_resMode);
    pthread_mutex_unlock(&g_cfg_lock);
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}

static const APP_PARAM_SNS_CFG_T* supported_sensors[] = {&sns_cfg_ov5647, &sns_cfg_sc530ai, &sns_cfg_gc2053};

// sensor max capability: {type, width, height, max fps}
typedef struct {
    SENSOR_TYPE_E enSnsType;
    uint16_t u16Width;
    uint16_t u16Height;
    uint8_t u8Fps;
} APP_SNS_MAX_RES_S;

static const APP_SNS_MAX_RES_S sns_max_res_tbl[] = {
    {SENSOR_OV_OV5647, 2592, 1944, 15},
    {SENSOR_SMS_SC530AI_2L, 2880, 1620, 30},
    {SENSOR_GCORE_GC2053, 1920, 1080, 30},
};

static int sns_max_res_lookup(SENSOR_TYPE_E sns_type, uint16_t* w, uint16_t* h, uint8_t* fps) {
    if (sns_type == 0) {
        return -1;
    }
    for (uint32_t i = 0; i < sizeof(sns_max_res_tbl) / sizeof(sns_max_res_tbl[0]); i++) {
        if (sns_max_res_tbl[i].enSnsType == sns_type) {
            if (w) *w = sns_max_res_tbl[i].u16Width;
            if (h) *h = sns_max_res_tbl[i].u16Height;
            if (fps) *fps = sns_max_res_tbl[i].u8Fps;
            return 0;
        }
    }
    return -1;
}

int app_ipcam_Param_SetResMode(APP_RES_MODE_E mode) {
    if (tls_in_video_cb) return -EDEADLK;
    pthread_mutex_lock(&g_rt_lock);
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        pthread_mutex_unlock(&g_rt_lock);
        return -EBUSY;
    }
    pthread_mutex_lock(&g_cfg_lock);
    s_resMode = mode;
    pthread_mutex_unlock(&g_cfg_lock);
    pthread_mutex_unlock(&g_rt_lock);
    return CVI_SUCCESS;
}

APP_RES_MODE_E app_ipcam_Param_GetResMode(void) {
    pthread_mutex_lock(&g_cfg_lock);
    APP_RES_MODE_E mode = s_resMode;
    pthread_mutex_unlock(&g_cfg_lock);
    return mode;
}

int app_ipcam_Get_SnsMaxRes(uint16_t* w, uint16_t* h, uint8_t* fps) {
    pthread_mutex_lock(&g_cfg_lock);
    SENSOR_TYPE_E sns_type = app_ipcam_Vi_Param_Get()->astSensorCfg[0].enSnsType;
    pthread_mutex_unlock(&g_cfg_lock);
    return sns_max_res_lookup(sns_type, w, h, fps);
}

static const APP_PARAM_SNS_CFG_T* vi_sensor_identify(void) {
    VI_PIPE ViPipe = 0;
    CVI_S32 s32Ret = CVI_SUCCESS;
    const APP_PARAM_SNS_CFG_T* pstSnsCfg;
    ISP_SNS_OBJ_S* pfnSnsObj = CVI_NULL;

    for (int i = 0; i < sizeof(supported_sensors) / sizeof(supported_sensors[0]); i++) {
        pstSnsCfg = supported_sensors[i];
        pfnSnsObj = app_ipcam_SnsObj_Get(pstSnsCfg->enSnsType);
        if (CVI_NULL == pfnSnsObj) {
            continue;
        }

        ISP_SNS_COMMBUS_U sns_bus_info;
        memset(&sns_bus_info, 0, sizeof(ISP_SNS_COMMBUS_U));
        sns_bus_info.s8I2cDev = (pstSnsCfg->s32BusId >= 0) ? (CVI_S8)pstSnsCfg->s32BusId : 0x3;
        if (pfnSnsObj->pfnSetBusInfo) {
            s32Ret = pfnSnsObj->pfnSetBusInfo(ViPipe, sns_bus_info);
            if (CVI_SUCCESS != s32Ret) {
                return CVI_NULL;
            }
        }

        if (pfnSnsObj->pfnPatchI2cAddr) {
            pfnSnsObj->pfnPatchI2cAddr(pstSnsCfg->s32I2cAddr);
        }

        if (pfnSnsObj->pfnSnsProbe) {
            s32Ret = pfnSnsObj->pfnSnsProbe(ViPipe);
            if (s32Ret == CVI_SUCCESS) {
                return pstSnsCfg;
            }
        }
    }

    return CVI_NULL;
}

char* app_ipcam_Isp_pq_bin(void) {
    pthread_mutex_lock(&g_cfg_lock);
    SENSOR_TYPE_E sns_type = app_ipcam_Vi_Param_Get()->astSensorCfg[0].enSnsType;
    pthread_mutex_unlock(&g_cfg_lock);

    if (sns_type == SENSOR_SMS_SC530AI_2L) {
        return (char*)"/mnt/cfg/param/sms_sc530ai_2l_sdr.bin";
    } else if (sns_type == SENSOR_GCORE_GC2053) {
        return (char*)"/mnt/cfg/param/gcore_gc2053_sdr.bin";
    }
    return (char*)"/mnt/cfg/param/ov_ov5647_sdr.bin";
}

static void fix_vi_chn_cfg(const APP_PARAM_SNS_CFG_T* pstSnsCfg, APP_PARAM_CHN_CFG_T* chn_cfg) {
    if (SENSOR_SMS_SC530AI_2L == pstSnsCfg->enSnsType) {
        chn_cfg->u32Width  = 2880;
        chn_cfg->u32Height = 1620;
    }
}

static void fix_vi_grp_attr(const APP_PARAM_SNS_CFG_T* pstSnsCfg, VPSS_GRP_ATTR_S* grp_attr) {
    if (SENSOR_SMS_SC530AI_2L == pstSnsCfg->enSnsType) {
        grp_attr->u32MaxW = 2880;
        grp_attr->u32MaxH = 1620;
    }
}

// apply APP_RES_MODE_MAX on top of the sensor defaults: run VI/VPSS at the
// sensor's native maximum instead of 1080p (no-op when max == 1080p).
static void apply_res_mode_max_on(APP_PARAM_SNS_CFG_T* sns_cfg, APP_PARAM_CHN_CFG_T* chn_cfg, VPSS_GRP_ATTR_S* grp_attr, APP_RES_MODE_E res_mode) {
    uint16_t w = 0, h = 0;
    uint8_t fps = 0;

    if (res_mode != APP_RES_MODE_MAX) {
        return;
    }
    if (sns_max_res_lookup(sns_cfg->enSnsType, &w, &h, &fps) != 0) {
        return;
    }
    if (w == chn_cfg->u32Width && h == chn_cfg->u32Height) {
        return; // sensor max equals the default, nothing to do
    }

    chn_cfg->u32Width    = w;
    chn_cfg->u32Height   = h;
    chn_cfg->f32Fps      = fps;
    sns_cfg->s32Framerate = fps;
    grp_attr->u32MaxW    = w;
    grp_attr->u32MaxH    = h;
    /* NOTE: VI_OFFLINE_VPSS_OFFLINE was tried here for >1080p but the video
     * init blocks in the kernel (executor hang); the online path runs but
     * VPSS jobs never complete above 1080p geometry on this BSP. */
    APP_PROF_LOG_PRINT(LEVEL_INFO, "res mode MAX: %ux%u@%d\n", w, h, fps);
}

#define APP_IPCAM_CHN_NUM 3

extern ISP_SNS_MIRRORFLIP_TYPE_E g_aeOv5647_MirrorFip[VI_MAX_PIPE_NUM];
extern ISP_SNS_MIRRORFLIP_TYPE_E g_aeGc2053_MirrorFip[VI_MAX_PIPE_NUM];
// extern ISP_SNS_MIRRORFLIP_TYPE_E g_aesc530ai_MirrorFip[VI_MAX_PIPE_NUM];

int video_param_load_locked(void) {
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        return -EBUSY;
    }
    const APP_PARAM_SNS_CFG_T* pstSnsCfg = vi_sensor_identify();
    if (CVI_NULL == pstSnsCfg) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "vi sensor not found\n");
        return CVI_ERR_VI_INVALID_DEVID;
    }

    APP_PARAM_SYS_CFG_S st_sys = {0}, *sys = &st_sys;
    APP_PARAM_VI_CTX_S st_vi = {0}, *vi = &st_vi;
    APP_PARAM_VPSS_CFG_T st_vpss = {0}, *vpss = &st_vpss;
    APP_PARAM_VENC_CTX_S st_venc = {0}, *venc = &st_venc;

    pthread_mutex_lock(&g_cfg_lock);
    APP_RES_MODE_E res_mode = s_resMode;

    // sys
    sys->vb_pool_num         = APP_IPCAM_CHN_NUM;
    for (uint32_t i = 0; i < sys->vb_pool_num; i++) {
        sys->vb_pool[i] = vbpool;
    }
    sys->stVIVPSSMode.aenMode[0] = VI_OFFLINE_VPSS_ONLINE;
    sys->stVPSSMode.enMode       = VPSS_MODE_SINGLE;
    sys->stVPSSMode.aenInput[0]  = VPSS_INPUT_ISP;  // VPSS_INPUT_MEM;
    sys->stVPSSMode.aenInput[1]  = VPSS_INPUT_ISP;
    sys->stVPSSMode.ViPipe[0]    = 0;
    sys->stVPSSMode.ViPipe[1]    = 0;
    sys->bSBMEnable              = 0;

    // vi
    vi->u32WorkSnsCnt            = 1;
    vi->astSensorCfg[0]          = *pstSnsCfg;
    vi->astSensorCfg[0].s32SnsId = 0;
    vi->astDevInfo[0]            = dev_cfg;
    vi->astDevInfo[0].ViDev      = 0;
    vi->astPipeInfo[0]           = pipe_cfg;
    vi->astChnInfo[0]            = chn_cfg;
    vi->astChnInfo[0].s32ChnId   = 0;
    vi->astIspCfg[0].bAfFliter   = 0;
    fix_vi_chn_cfg(pstSnsCfg, &vi->astChnInfo[0]);

    // vpss
    vpss->u32GrpCnt            = 1;
    vpss->astVpssGrpCfg[0]     = vpss_grp;
    APP_VPSS_GRP_CFG_T* pgrp   = &vpss->astVpssGrpCfg[0];
    pgrp->VpssGrp              = 0;
    pgrp->stVpssGrpAttr        = grp_attr;
    fix_vi_grp_attr(pstSnsCfg, &pgrp->stVpssGrpAttr);

    // sensor max resolution mode (applied after the sensor defaults)
    apply_res_mode_max_on(&vi->astSensorCfg[0], &vi->astChnInfo[0], &pgrp->stVpssGrpAttr, res_mode);
    if (res_mode == APP_RES_MODE_MAX) {
        // 5MP-class pools (~7.7MB/frame) blow the ION budget at the default
        // 4 blocks per pool — cap every pool at 2 blocks in max mode
        for (uint32_t i = 0; i < sys->vb_pool_num; i++) {
            sys->vb_pool[i].vb_blk_num = 2;
        }
    }
    pgrp->stVpssGrpAttr.u8VpssDev = 0;
    pgrp->bBindMode               = 0;
    pgrp->astChn[0].enModId       = CVI_ID_VI;  // src
    pgrp->astChn[0].s32DevId      = 0;
    pgrp->astChn[0].s32ChnId      = 0;
    pgrp->astChn[1].enModId       = CVI_ID_VPSS;  // src
    pgrp->astChn[1].s32DevId      = 0;
    pgrp->astChn[1].s32ChnId      = 0;
    for (uint32_t i = 0; i < APP_IPCAM_CHN_NUM; i++) {
        pgrp->abChnEnable[i]    = 0;  // default disabled
        pgrp->aAttachEn[i]      = 0;
        pgrp->aAttachPool[i]    = i;
        pgrp->astVpssChnAttr[i] = chn_attr;
    }

    // venc
    venc->s32VencChnCnt        = APP_IPCAM_CHN_NUM;
    for (int i = 0; i < venc->s32VencChnCnt; i++) {
        video_param_set_venc_type_on(venc, i, PT_H264, res_mode);
    }

    for (int i = 0; i < VI_MAX_PIPE_NUM; i++) {
        g_aeOv5647_MirrorFip[i] = ISP_SNS_NORMAL;
        g_aeGc2053_MirrorFip[i] = ISP_SNS_NORMAL;
    }
    *app_ipcam_Sys_Param_Get()  = st_sys;
    *app_ipcam_Vi_Param_Get()   = st_vi;
    *app_ipcam_Vpss_Param_Get() = st_vpss;
    *app_ipcam_Venc_Param_Get() = st_venc;
    pthread_mutex_unlock(&g_cfg_lock);

    return CVI_SUCCESS;
}

int app_ipcam_Param_Load(void) {
    if (tls_in_video_cb) return -EDEADLK;
    pthread_mutex_lock(&g_rt_lock);
    int ret = video_param_load_locked();
    pthread_mutex_unlock(&g_rt_lock);
    return ret;
}
