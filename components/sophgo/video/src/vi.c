#include <string.h>
#include <unistd.h>
#include <linux/cvi_comm_sys.h>

#include <cvi_ae.h>
#include <cvi_awb.h>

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

static APP_PARAM_VI_CTX_S g_stViCtx, *g_pstViCtx = &g_stViCtx;
// static APP_PARAM_VI_PM_DATA_S ViPmData[VI_MAX_DEV_NUM] = { 0 };

/**************************************************************************
 *                 E X T E R N A L    R E F E R E N C E S                 *
 **************************************************************************/

/**************************************************************************
 *               F U N C T I O N    D E C L A R A T I O N S               *
 **************************************************************************/

APP_PARAM_VI_CTX_S* app_ipcam_Vi_Param_Get(void) {
    return g_pstViCtx;
}

static bool vi_sensor_is_empty(uint32_t i) {
    if (i >= VI_MAX_DEV_NUM) {
        return true;
    }
    const vi_sns_runtime_t *sns = &g_rt.vi.sns[i];
    const vi_chn_runtime_t *chn = &g_rt.vi.chn[i];
    if (sns->sns_cb_reg || sns->dev_enabled || sns->sns_reset_released ||
        sns->mclk_enabled || sns->mipi_reset_asserted ||
        chn->flip_cb_reg || chn->chn_enabled) {
        return false;
    }
    for (int j = 0; j < WDR_MAX_PIPE_NUM; j++) {
        if (g_rt.vi.pipe_stage[i][j] != VI_PIPE_EMPTY) {
            return false;
        }
    }
    return video_isp_is_empty(i);
}

bool video_vi_isp_is_empty(void) {
    if (g_rt.vi.vi_open || g_rt.vi.vi_close_uncertain) {
        return false;
    }
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (!vi_sensor_is_empty(i)) {
            return false;
        }
    }
    return true;
}

static int vi_sensor_start_locked(void) {
    const APP_PARAM_VI_CTX_S* g_pstViCtx = &g_rt.snap.vi;
    CVI_S32 s32Ret = CVI_SUCCESS;

    CVI_S32 s32SnsId;
    VI_PIPE ViPipe;

    ISP_SNS_OBJ_S* pfnSnsObj = CVI_NULL;
    RX_INIT_ATTR_S rx_init_attr;
    ISP_INIT_ATTR_S isp_init_attr;
    ISP_SNS_COMMBUS_U sns_bus_info;
    ALG_LIB_S ae_lib;
    ALG_LIB_S awb_lib;
    ISP_SENSOR_EXP_FUNC_S isp_sensor_exp_func;
    ISP_PUB_ATTR_S stPubAttr;
    ISP_CMOS_SENSOR_IMAGE_MODE_S isp_cmos_sensor_image_mode;

    for (CVI_U32 i = 0; i < g_pstViCtx->u32WorkSnsCnt; i++) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg = &g_pstViCtx->astSensorCfg[i];
        const APP_PARAM_CHN_CFG_T* pstChnCfg = &g_pstViCtx->astChnInfo[i];
        s32SnsId                       = pstSnsCfg->s32SnsId;
        ViPipe                         = pstChnCfg->s32ChnId;

        if (s32SnsId < 0 || s32SnsId >= VI_MAX_DEV_NUM) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "invalid sensor id: %d\n", s32SnsId);
            return -EINVAL;
        }
        if (ViPipe < 0 || ViPipe >= VI_MAX_DEV_NUM) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "invalid chn/pipe id: %d\n", ViPipe);
            return -EINVAL;
        }
        g_rt.vi.sns[i].vi_dev   = ViPipe;
        g_rt.vi.sns[i].mipi_dev = pstSnsCfg->MipiDev;
        g_rt.isp[i].vi_pipe     = ViPipe;

        APP_PROF_LOG_PRINT(LEVEL_INFO, "enSnsType enum: %d\n", pstSnsCfg->enSnsType);
        pfnSnsObj = app_ipcam_SnsObj_Get(pstSnsCfg->enSnsType);
        if (pfnSnsObj == CVI_NULL) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "sensor obj(%d) is null\n", ViPipe);
            return CVI_FAILURE;
        }

        memset(&rx_init_attr, 0, sizeof(RX_INIT_ATTR_S));
        rx_init_attr.MipiDev = pstSnsCfg->MipiDev;
        if (pstSnsCfg->bMclkEn) {
            rx_init_attr.stMclkAttr.bMclkEn = CVI_TRUE;
            rx_init_attr.stMclkAttr.u8Mclk  = pstSnsCfg->u8Mclk;
        }

        for (CVI_U32 i = 0; i < (CVI_U32)sizeof(rx_init_attr.as16LaneId) / sizeof(CVI_S16); i++) {
            rx_init_attr.as16LaneId[i] = pstSnsCfg->as16LaneId[i];
        }
        for (CVI_U32 i = 0; i < (CVI_U32)sizeof(rx_init_attr.as8PNSwap) / sizeof(CVI_S8); i++) {
            rx_init_attr.as8PNSwap[i] = pstSnsCfg->as8PNSwap[i];
        }

        if (pfnSnsObj->pfnPatchRxAttr) {
            s32Ret = pfnSnsObj->pfnPatchRxAttr(&rx_init_attr);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnPatchRxAttr(%d) failed!\n", ViPipe);
        }

        s32Ret = app_ipcam_Isp_InitAttr_Get(pstSnsCfg->enSnsType, pstChnCfg->enWDRMode, &isp_init_attr);
        APP_IPCAM_CHECK_RET(s32Ret, "app_ipcam_Isp_InitAttr_Get(%d) failed!\n", ViPipe);

        isp_init_attr.u16UseHwSync = pstSnsCfg->bHwSync;
        if (pfnSnsObj->pfnSetInit) {
            s32Ret = pfnSnsObj->pfnSetInit(ViPipe, &isp_init_attr);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnSetInit(%d) failed!\n", ViPipe);
        }

        memset(&sns_bus_info, 0, sizeof(ISP_SNS_COMMBUS_U));
        sns_bus_info.s8I2cDev = (pstSnsCfg->s32BusId >= 0) ? (CVI_S8)pstSnsCfg->s32BusId : 0x3;
        if (pfnSnsObj->pfnSetBusInfo) {
            s32Ret = pfnSnsObj->pfnSetBusInfo(ViPipe, sns_bus_info);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnSetBusInfo(%d) failed!\n", ViPipe);
        }

        if (pfnSnsObj->pfnPatchI2cAddr) {
            pfnSnsObj->pfnPatchI2cAddr(pstSnsCfg->s32I2cAddr);
        }

        awb_lib.s32Id = ViPipe;
        ae_lib.s32Id  = ViPipe;
        strcpy(ae_lib.acLibName, CVI_AE_LIB_NAME);    //, sizeof(CVI_AE_LIB_NAME));
        strcpy(awb_lib.acLibName, CVI_AWB_LIB_NAME);  //, sizeof(CVI_AWB_LIB_NAME));
        if (pfnSnsObj->pfnRegisterCallback) {
            s32Ret = pfnSnsObj->pfnRegisterCallback(ViPipe, &ae_lib, &awb_lib);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnRegisterCallback(%d) failed!\n", ViPipe);
            g_rt.vi.sns[i].sns_cb_reg = true;
        }

        memset(&isp_cmos_sensor_image_mode, 0, sizeof(ISP_CMOS_SENSOR_IMAGE_MODE_S));
        if (app_ipcam_Isp_PubAttr_Get(pstSnsCfg->enSnsType, &stPubAttr) != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_INFO, "Can't get sns attr\n");
            return CVI_FAILURE;
        }
        isp_cmos_sensor_image_mode.u16Width  = pstChnCfg->u32Width;
        isp_cmos_sensor_image_mode.u16Height = pstChnCfg->u32Height;
        isp_cmos_sensor_image_mode.f32Fps    = stPubAttr.f32FrameRate;
        APP_PROF_LOG_PRINT(LEVEL_INFO,
                           "sensor %d, Width %d, Height %d, FPS %f, wdrMode %d, pfnSnsObj %p\n",
                           s32SnsId,
                           isp_cmos_sensor_image_mode.u16Width,
                           isp_cmos_sensor_image_mode.u16Height,
                           isp_cmos_sensor_image_mode.f32Fps,
                           pstChnCfg->enWDRMode,
                           pfnSnsObj);

        if (pfnSnsObj->pfnExpSensorCb) {
            s32Ret = pfnSnsObj->pfnExpSensorCb(&isp_sensor_exp_func);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnExpSensorCb(%d) failed!\n", ViPipe);

            isp_sensor_exp_func.pfn_cmos_sensor_global_init(ViPipe);

            s32Ret = isp_sensor_exp_func.pfn_cmos_set_image_mode(ViPipe, &isp_cmos_sensor_image_mode);
            APP_IPCAM_CHECK_RET(s32Ret, "pfn_cmos_set_image_mode(%d) failed!\n", ViPipe);

            s32Ret = isp_sensor_exp_func.pfn_cmos_set_wdr_mode(ViPipe, pstChnCfg->enWDRMode);
            APP_IPCAM_CHECK_RET(s32Ret, "pfn_cmos_set_wdr_mode(%d) failed!\n", ViPipe);
            g_rt.vi.sns[i].exp_cb_inited = true;
        }
    }

    return CVI_SUCCESS;
}

static int vi_mipi_start_locked(void) {
    const APP_PARAM_VI_CTX_S* g_pstViCtx = &g_rt.snap.vi;
    CVI_S32 s32Ret;
    VI_PIPE ViPipe;
    combo_dev_t mipi_dev;
    ISP_SNS_OBJ_S* pfnSnsObj = CVI_NULL;
    SNS_COMBO_DEV_ATTR_S combo_dev_attr;

    for (CVI_U32 i = 0; i < g_pstViCtx->u32WorkSnsCnt; i++) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg = &g_pstViCtx->astSensorCfg[i];
        const APP_PARAM_CHN_CFG_T* pstChnCfg = &g_pstViCtx->astChnInfo[i];
        vi_sns_runtime_t* sns = &g_rt.vi.sns[i];
        ViPipe                = pstChnCfg->s32ChnId;
        mipi_dev              = sns->mipi_dev;

        pfnSnsObj = app_ipcam_SnsObj_Get(pstSnsCfg->enSnsType);
        if (pfnSnsObj == CVI_NULL) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "sensor obj(%d) is null\n", ViPipe);
            return CVI_FAILURE;
        }

        memset(&combo_dev_attr, 0, sizeof(SNS_COMBO_DEV_ATTR_S));
        if (pfnSnsObj->pfnGetRxAttr) {
            s32Ret = pfnSnsObj->pfnGetRxAttr(ViPipe, &combo_dev_attr);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnGetRxAttr(%d) failed!\n", ViPipe);
            mipi_dev      = combo_dev_attr.devno;
            sns->mipi_dev = mipi_dev;
            APP_PROF_LOG_PRINT(LEVEL_INFO, "sensor %d devno %d\n", i, mipi_dev);
        }

        s32Ret = CVI_MIPI_SetSensorReset(mipi_dev, 1);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_MIPI_SetSensorReset(%d) failed!\n", mipi_dev);

        s32Ret = CVI_MIPI_SetMipiReset(mipi_dev, 1);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_MIPI_SetMipiReset(%d) failed!\n", mipi_dev);

        if ((pstSnsCfg->enSnsType == SENSOR_VIVO_MCS369) || (pstSnsCfg->enSnsType == SENSOR_VIVO_MCS369Q)) {
            CVI_MIPI_SetClkEdge(mipi_dev, 0);
        }

        s32Ret = CVI_MIPI_SetMipiAttr(mipi_dev, (CVI_VOID*)&combo_dev_attr);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_MIPI_SetMipiAttr(%d) failed!\n", mipi_dev);
        sns->mipi_attr_set       = true;
        sns->mipi_reset_asserted = true;

        s32Ret = CVI_MIPI_SetSensorClock(mipi_dev, 1);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_MIPI_SetSensorClock(%d) failed!\n", mipi_dev);
        sns->mclk_enabled = true;

        usleep(20);
        s32Ret = CVI_MIPI_SetSensorReset(mipi_dev, 0);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_MIPI_SetSensorReset(%d) failed!\n", mipi_dev);
        sns->sns_reset_released = true;

        if (pfnSnsObj->pfnSnsProbe) {
            s32Ret = pfnSnsObj->pfnSnsProbe(ViPipe);
            APP_IPCAM_CHECK_RET(s32Ret, "pfnSnsProbe(%d) failed!\n", ViPipe);
            sns->sns_probed = true;
        }
    }

    return CVI_SUCCESS;
}

static int vi_dev_start_locked(void) {
    const APP_PARAM_VI_CTX_S* g_pstViCtx = &g_rt.snap.vi;
    CVI_S32 s32Ret;

    VI_DEV ViDev;
    VI_DEV_ATTR_S stViDevAttr;

    for (CVI_U32 i = 0; i < g_pstViCtx->u32WorkSnsCnt; i++) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg = &g_pstViCtx->astSensorCfg[i];
        const APP_PARAM_CHN_CFG_T* pstChnCfg = &g_pstViCtx->astChnInfo[i];
        ViDev                          = pstChnCfg->s32ChnId;
        g_rt.vi.sns[i].vi_dev          = ViDev;
        app_ipcam_Vi_DevAttr_Get(pstSnsCfg->enSnsType, &stViDevAttr);

        stViDevAttr.stSize.u32Width     = pstChnCfg->u32Width;
        stViDevAttr.stSize.u32Height    = pstChnCfg->u32Height;
        stViDevAttr.stWDRAttr.enWDRMode = pstChnCfg->enWDRMode;
        stViDevAttr.stWDRAttr.u32CacheLine = pstChnCfg->u32Height;
        /* above 1080p the sensor timing does not work with the SBM slice
         * path (VPSS jobs never complete); fall back to the frame-based
         * dram pipeline by disabling SBM */
        if (pstChnCfg->u32Width > 1920)
            stViDevAttr.disEnableSbm = CVI_TRUE;
        s32Ret                          = CVI_VI_SetDevAttr(ViDev, &stViDevAttr);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_SetDevAttr(%d) failed!\n", ViDev);

        s32Ret = CVI_VI_EnableDev(ViDev);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_EnableDev(%d) failed!\n", ViDev);
        g_rt.vi.sns[i].dev_enabled = true;
    }

    return CVI_SUCCESS;
}

static int vi_pipe_start_locked(void) {
    const APP_PARAM_VI_CTX_S* g_pstViCtx = &g_rt.snap.vi;
    CVI_S32 s32Ret;

    VI_PIPE ViPipe;
    VI_PIPE_ATTR_S stViPipeAttr;

    for (CVI_U32 i = 0; i < g_pstViCtx->u32WorkSnsCnt; i++) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg  = &g_pstViCtx->astSensorCfg[i];
        const APP_PARAM_CHN_CFG_T* pstChnCfg  = &g_pstViCtx->astChnInfo[i];
        const APP_PARAM_PIPE_CFG_T* psPipeCfg = &g_pstViCtx->astPipeInfo[i];

        s32Ret = app_ipcam_Vi_PipeAttr_Get(pstSnsCfg->enSnsType, &stViPipeAttr);
        APP_IPCAM_CHECK_RET(s32Ret, "app_ipcam_Vi_PipeAttr_Get failed!\n");

        stViPipeAttr.u32MaxW        = pstChnCfg->u32Width;
        stViPipeAttr.u32MaxH        = pstChnCfg->u32Height;
        stViPipeAttr.enCompressMode = pstChnCfg->enCompressMode;

        for (int j = 0; j < WDR_MAX_PIPE_NUM; j++) {
            if ((psPipeCfg->aPipe[j] >= 0) && (psPipeCfg->aPipe[j] < WDR_MAX_PIPE_NUM)) {
                ViPipe = psPipeCfg->aPipe[j];

                s32Ret = CVI_VI_CreatePipe(ViPipe, &stViPipeAttr);
                APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_CreatePipe(%d) failed!\n", ViPipe);
                g_rt.vi.pipe_stage[i][j] = VI_PIPE_CREATED;

                s32Ret = CVI_VI_StartPipe(ViPipe);
                APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_StartPipe(%d) failed!\n", ViPipe);
                g_rt.vi.pipe_stage[i][j] = VI_PIPE_STARTED;
            }
        }
    }

    return CVI_SUCCESS;
}

static int vi_chn_start_locked(void) {
    const APP_PARAM_VI_CTX_S* g_pstViCtx = &g_rt.snap.vi;
    CVI_S32 s32Ret;

    VI_PIPE ViPipe;
    VI_CHN ViChn;
    VI_DEV_ATTR_S stViDevAttr;
    VI_CHN_ATTR_S stViChnAttr;
    ISP_SNS_OBJ_S* pstSnsObj = CVI_NULL;

    for (CVI_U32 i = 0; i < g_pstViCtx->u32WorkSnsCnt; i++) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg  = &g_pstViCtx->astSensorCfg[i];
        const APP_PARAM_CHN_CFG_T* pstChnCfg  = &g_pstViCtx->astChnInfo[i];
        const APP_PARAM_PIPE_CFG_T* psPipeCfg = &g_pstViCtx->astPipeInfo[i];
        ViPipe                         = pstChnCfg->s32ChnId;
        ViChn                          = pstChnCfg->s32ChnId;
        g_rt.vi.chn[i].vi_pipe         = ViPipe;
        g_rt.vi.chn[i].vi_chn          = ViChn;
        g_rt.vi.chn[i].mast_pipe_mode  = psPipeCfg->enMastPipeMode;

        pstSnsObj = app_ipcam_SnsObj_Get(pstSnsCfg->enSnsType);
        if (pstSnsObj == CVI_NULL) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "sensor obj(%d) is null\n", ViPipe);
            return CVI_FAILURE;
        }

        s32Ret = app_ipcam_Vi_DevAttr_Get(pstSnsCfg->enSnsType, &stViDevAttr);
        APP_IPCAM_CHECK_RET(s32Ret, "app_ipcam_Vi_DevAttr_Get(%d) failed!\n", ViPipe);

        s32Ret = app_ipcam_Vi_ChnAttr_Get(pstSnsCfg->enSnsType, &stViChnAttr);
        APP_IPCAM_CHECK_RET(s32Ret, "app_ipcam_Vi_ChnAttr_Get(%d) failed!\n", ViPipe);

        stViChnAttr.stSize.u32Width  = pstChnCfg->u32Width;
        stViChnAttr.stSize.u32Height = pstChnCfg->u32Height;
        stViChnAttr.enCompressMode   = pstChnCfg->enCompressMode;
        stViChnAttr.enPixelFormat    = pstChnCfg->enPixFormat;

        stViChnAttr.u32Depth = 3;  // depth
        // stViChnAttr.bLVDSflow        = (stViDevAttr.enIntfMode == VI_MODE_LVDS) ? 1 : 0;
        // stViChnAttr.u8TotalChnNum    = vt->ViConfig.s32WorkingViNum;

        /* fill the sensor orientation */
        stViChnAttr.bMirror = pstSnsCfg->u8Orien & ISP_SNS_MIRROR;
        stViChnAttr.bFlip   = pstSnsCfg->u8Orien & ISP_SNS_FLIP;

        s32Ret = CVI_VI_SetChnAttr(ViPipe, ViChn, &stViChnAttr);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_SetChnAttr(%d) failed!\n", ViPipe);

        if (pstSnsObj && pstSnsObj->pfnMirrorFlip) {
            s32Ret = CVI_VI_RegChnFlipMirrorCallBack(ViPipe, ViChn, (void*)pstSnsObj->pfnMirrorFlip);
            APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_RegChnFlipMirrorCallBack(%d) failed!\n", ViPipe);
            g_rt.vi.chn[i].flip_cb_reg = true;
        }

        s32Ret = CVI_VI_EnableChn(ViPipe, ViChn);
        APP_IPCAM_CHECK_RET(s32Ret, "CVI_VI_EnableChn(%d) failed!\n", ViPipe);
        g_rt.vi.chn[i].chn_enabled = true;

        {
            CVI_BOOL flip = CVI_FALSE;
            CVI_BOOL mirror = CVI_FALSE;
            CVI_VI_GetChnFlipMirror(ViPipe, ViChn, &flip, &mirror);
            if (getVideoFlip()) {
                flip = !flip;
            }
            if (getVideoMirror()) {
                mirror = !mirror;
            }
            CVI_VI_SetChnFlipMirror(ViPipe, ViChn, flip, mirror);
        }
    }
    return CVI_SUCCESS;
}

static int vi_isp_unregister_sensor_and_alg(uint32_t i) {
    vi_sns_runtime_t *sns = &g_rt.vi.sns[i];
    isp_runtime_t *isp    = &g_rt.isp[i];
    VI_PIPE ViPipe        = isp->vi_pipe;

    if (!sns->sns_cb_reg && !isp->ae_reg && !isp->awb_reg) {
        return CVI_SUCCESS;
    }

    ALG_LIB_S ae_lib;
    ALG_LIB_S awb_lib;
    ae_lib.s32Id  = ViPipe;
    awb_lib.s32Id = ViPipe;
    snprintf(ae_lib.acLibName, sizeof(ae_lib.acLibName), "%s", CVI_AE_LIB_NAME);
    snprintf(awb_lib.acLibName, sizeof(awb_lib.acLibName), "%s", CVI_AWB_LIB_NAME);

    if (sns->sns_cb_reg) {
        const APP_PARAM_SNS_CFG_T* pstSnsCfg = &g_rt.snap.vi.astSensorCfg[i];
        ISP_SNS_OBJ_S *pfnSnsObj = app_ipcam_SnsObj_Get(pstSnsCfg->enSnsType);
        if (pfnSnsObj == CVI_NULL || pfnSnsObj->pfnUnRegisterCallback == CVI_NULL) {
            return CVI_FAILURE;
        }
        CVI_S32 s32Ret = pfnSnsObj->pfnUnRegisterCallback(ViPipe, &ae_lib, &awb_lib);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "pfnUnRegisterCallback(%d) fail: %#x\n", ViPipe, s32Ret);
            return s32Ret;
        }
        sns->sns_cb_reg = false;
    }
    if (!sns->sns_cb_reg && isp->ae_reg) {
        CVI_S32 s32Ret = CVI_AE_UnRegister(ViPipe, &ae_lib);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_AE_UnRegister(%d) fail: %#x\n", ViPipe, s32Ret);
            return s32Ret;
        }
        isp->ae_reg = false;
    }
    if (!sns->sns_cb_reg && !isp->ae_reg && isp->awb_reg) {
        CVI_S32 s32Ret = CVI_AWB_UnRegister(ViPipe, &awb_lib);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_AWB_UnRegister(%d) fail: %#x\n", ViPipe, s32Ret);
            return s32Ret;
        }
        isp->awb_reg = false;
    }
    return CVI_SUCCESS;
}

static int vi_teardown_sensor_locked(uint32_t i) {
    isp_runtime_t *isp    = &g_rt.isp[i];
    vi_chn_runtime_t *chn = &g_rt.vi.chn[i];
    vi_sns_runtime_t *sns = &g_rt.vi.sns[i];
    CVI_S32 s32Ret;

    if (isp->thread_joinable || isp->thread_join_failed || isp->isp_inited || isp->mem_inited ||
        isp->exit_state == ISP_EXIT_UNCERTAIN) {
        return -EBUSY;
    }

    if (chn->flip_cb_reg) {
        s32Ret = CVI_VI_UnRegChnFlipMirrorCallBack(chn->vi_pipe, chn->vi_chn);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_UnRegChnFlipMirrorCallBack failed with %#x\n", s32Ret);
            return s32Ret;
        }
        chn->flip_cb_reg = false;
    }
    if (!chn->flip_cb_reg && chn->chn_enabled) {
        if (chn->mast_pipe_mode == VI_OFFLINE_VPSS_OFFLINE ||
            chn->mast_pipe_mode == VI_ONLINE_VPSS_OFFLINE) {
            s32Ret = CVI_VI_DisableChn(chn->vi_pipe, chn->vi_chn);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_DisableChn failed with %#x!\n", s32Ret);
                return s32Ret;
            }
        }
        chn->chn_enabled = false;
    }
    if (chn->flip_cb_reg || chn->chn_enabled) {
        return -EBUSY;
    }

    const APP_PARAM_PIPE_CFG_T* psPipeCfg = &g_rt.snap.vi.astPipeInfo[i];
    for (int j = 0; j < WDR_MAX_PIPE_NUM; j++) {
        VI_PIPE ViPipe = psPipeCfg->aPipe[j];
        if (ViPipe < 0 || ViPipe >= WDR_MAX_PIPE_NUM) {
            continue;
        }
        if (g_rt.vi.pipe_stage[i][j] == VI_PIPE_STARTED) {
            s32Ret = CVI_VI_StopPipe(ViPipe);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_StopPipe(%d) failed with %#x!\n", ViPipe, s32Ret);
                return s32Ret;
            }
            g_rt.vi.pipe_stage[i][j] = VI_PIPE_CREATED;
        }
        if (g_rt.vi.pipe_stage[i][j] == VI_PIPE_CREATED) {
            s32Ret = CVI_VI_DestroyPipe(ViPipe);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_DestroyPipe(%d) failed with %#x!\n", ViPipe, s32Ret);
                return s32Ret;
            }
            g_rt.vi.pipe_stage[i][j] = VI_PIPE_EMPTY;
        }
    }
    for (int j = 0; j < WDR_MAX_PIPE_NUM; j++) {
        if (g_rt.vi.pipe_stage[i][j] != VI_PIPE_EMPTY) {
            return -EBUSY;
        }
    }

    if (sns->dev_enabled) {
        s32Ret = CVI_VI_DisableDev(sns->vi_dev);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VI_DisableDev(%d) failed with %#x!\n", sns->vi_dev, s32Ret);
            return s32Ret;
        }
        sns->dev_enabled = false;
    }
    if (sns->sns_reset_released) {
        s32Ret = CVI_MIPI_SetSensorReset(sns->mipi_dev, 1);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_MIPI_SetSensorReset(%d) failed with %#x!\n", sns->mipi_dev, s32Ret);
            return s32Ret;
        }
        sns->sns_reset_released = false;
    }
    if (sns->mclk_enabled) {
        s32Ret = CVI_MIPI_SetSensorClock(sns->mipi_dev, 0);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_MIPI_SetSensorClock(%d) failed with %#x!\n", sns->mipi_dev, s32Ret);
            return s32Ret;
        }
        sns->mclk_enabled = false;
    }
    if (sns->mipi_reset_asserted) {
        s32Ret = CVI_MIPI_SetMipiReset(sns->mipi_dev, 1);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_MIPI_SetMipiReset(%d) failed with %#x!\n", sns->mipi_dev, s32Ret);
            return s32Ret;
        }
        sns->mipi_reset_asserted = false;
    }
    sns->exp_cb_inited = false;
    sns->mipi_attr_set = false;
    sns->sns_probed    = false;

    return vi_isp_unregister_sensor_and_alg(i);
}

int video_vi_isp_teardown_locked(void) {
    if (!video_vpss_is_empty()) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "VI/ISP teardown blocked by active VPSS\n");
        return -EBUSY;
    }

    int first_err = video_isp_stop_locked();

    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        int rc = vi_teardown_sensor_locked(i);
        if (rc != CVI_SUCCESS && first_err == CVI_SUCCESS) {
            first_err = rc;
        }
    }

    bool all_sensors_empty = true;
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (!vi_sensor_is_empty(i)) {
            all_sensors_empty = false;
            break;
        }
    }

    if (g_rt.vi.vi_open && all_sensors_empty) {
        if (g_rt.vi.vi_close_uncertain) {
            if (first_err == CVI_SUCCESS) {
                first_err = -EIO;
            }
        } else {
            CVI_S32 rc = CVI_SYS_VI_Close();
            if (rc == CVI_SUCCESS) {
                g_rt.vi.vi_open            = false;
                g_rt.vi.vi_close_uncertain = false;
                g_rt.vi.work_sns_cnt       = 0;
            } else {
                g_rt.vi.vi_close_uncertain = true;
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_VI_Close failed with %#x!\n", rc);
                if (first_err == CVI_SUCCESS) {
                    first_err = rc;
                }
            }
        }
    }

    return first_err;
}

int video_vi_isp_init_locked(void) {
    const APP_PARAM_VI_CTX_S *vi_cfg = &g_rt.snap.vi;
    if (vi_cfg->u32WorkSnsCnt == 0 || vi_cfg->u32WorkSnsCnt > VI_MAX_DEV_NUM) {
        return -EINVAL;
    }
    for (uint32_t i = 0; i < vi_cfg->u32WorkSnsCnt; i++) {
        if (vi_cfg->astChnInfo[i].s32ChnId < 0 || vi_cfg->astChnInfo[i].s32ChnId >= VI_MAX_DEV_NUM) {
            return -EINVAL;
        }
    }
    if (!video_vi_isp_is_empty()) {
        return -EBUSY;
    }

    CVI_S32 s32Ret = CVI_SYS_VI_Open();
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_VI_Open failed with %#x\n", s32Ret);
        return s32Ret;
    }
    g_rt.vi.vi_open            = true;
    g_rt.vi.vi_close_uncertain = false;
    g_rt.vi.work_sns_cnt       = vi_cfg->u32WorkSnsCnt;

    if ((s32Ret = vi_sensor_start_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = vi_mipi_start_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = vi_dev_start_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = vi_pipe_start_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = video_isp_init_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = video_isp_start_locked()) != CVI_SUCCESS) return s32Ret;
    if ((s32Ret = vi_chn_start_locked()) != CVI_SUCCESS) return s32Ret;

    return CVI_SUCCESS;
}

int video_vi_isp_unregister_all_locked(void) {
    if (!video_vpss_is_empty()) {
        return -EPERM;
    }
    int first_err = CVI_SUCCESS;
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        const isp_runtime_t *isp    = &g_rt.isp[i];
        const vi_chn_runtime_t *chn = &g_rt.vi.chn[i];
        const vi_sns_runtime_t *sns = &g_rt.vi.sns[i];
        if (isp->thread_joinable || isp->thread_join_failed || isp->isp_inited || isp->mem_inited ||
            isp->exit_state == ISP_EXIT_UNCERTAIN ||
            chn->flip_cb_reg || chn->chn_enabled ||
            sns->dev_enabled || sns->sns_reset_released ||
            sns->mclk_enabled || sns->mipi_reset_asserted) {
            return -EPERM;
        }
        for (int j = 0; j < WDR_MAX_PIPE_NUM; j++) {
            if (g_rt.vi.pipe_stage[i][j] != VI_PIPE_EMPTY) {
                return -EPERM;
            }
        }
        int rc = vi_isp_unregister_sensor_and_alg(i);
        if (rc != CVI_SUCCESS && first_err == CVI_SUCCESS) {
            first_err = rc;
        }
    }
    return first_err;
}

int app_ipcam_Vi_DeInit(void) {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) {
        return lrc;
    }
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VI_DEINIT);
    if (auth != 0) {
        video_rt_lock_leave();
        return auth;
    }
    int ret = video_vi_isp_teardown_locked();
    video_legacy_finish_locked(ret);
    video_rt_lock_leave();
    return ret;
}

int app_ipcam_Vi_Init() {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) {
        return lrc;
    }
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VI_INIT);
    if (auth != 0) {
        video_rt_lock_leave();
        return auth;
    }
    pthread_mutex_lock(&g_cfg_lock);
    g_rt.snap.vi = *app_ipcam_Vi_Param_Get();
    pthread_mutex_unlock(&g_cfg_lock);

    int ret = video_vi_isp_init_locked();
    if (ret != CVI_SUCCESS) {
        video_vi_isp_teardown_locked();
    }
    video_legacy_finish_locked(ret);
    video_rt_lock_leave();
    return ret;
}
