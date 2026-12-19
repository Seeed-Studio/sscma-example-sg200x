
#include <sys/prctl.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#include <cvi_type.h>
#include <cvi_vpss.h>
#include <cvi_ae.h>

#include "video_internal.h"

#define P_MAX_SIZE (2048 * 1024) //P oversize 512K lost it
/**************************************************************************
 *                              M A C R O S                               *
 **************************************************************************/
#define H26X_MAX_NUM_PACKS      8
#define JPEG_MAX_NUM_PACKS      1

/**************************************************************************
 *                           C O N S T A N T S                            *
 **************************************************************************/

/**************************************************************************
 *                          D A T A    T Y P E S                          *
 **************************************************************************/

/**************************************************************************
 *                         G L O B A L    D A T A                         *
 **************************************************************************/
static APP_PARAM_VENC_CTX_S g_stVencCtx = { 0 }, *g_pstVencCtx = &g_stVencCtx;

static void *g_pDataCtx[VENC_CHN_MAX] = { NULL };
static void *g_pUserData[VENC_CHN_MAX][APP_DATA_COMSUMES_MAX] = { NULL };
static pfpDataConsumes g_Consumes[VENC_CHN_MAX][APP_DATA_COMSUMES_MAX] = { NULL };
static pthread_mutex_t g_cb_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cb_done_cond = PTHREAD_COND_INITIALIZER;
static int g_cb_inflight[VENC_CHN_MAX][APP_DATA_COMSUMES_MAX] = { { 0 } };
static int g_cb_unregistering[VENC_CHN_MAX][APP_DATA_COMSUMES_MAX] = { { 0 } };

/**************************************************************************
 *                 E X T E R N A L    R E F E R E N C E S                 *
 **************************************************************************/

/**************************************************************************
 *               F U N C T I O N    D E C L A R A T I O N S               *
 **************************************************************************/

APP_PARAM_VENC_CTX_S *app_ipcam_Venc_Param_Get(void)
{
    return g_pstVencCtx;
}

int app_ipcam_Venc_Consumes_Set(int chn, int index, pfpDataConsumes consume, void *pUserData)
{
    if (chn < 0 || chn >= VENC_CHN_MAX || index < 0 || index >= APP_DATA_COMSUMES_MAX) {
        return -EINVAL;
    }
    if (consume == NULL) {
        if (tls_in_video_cb) {
            return -EDEADLK;
        }
        pthread_mutex_lock(&g_cb_lock);
        g_Consumes[chn][index] = NULL;
        g_pUserData[chn][index] = NULL;
        g_cb_unregistering[chn][index]++;
        while (g_cb_inflight[chn][index] > 0) {
            pthread_cond_wait(&g_cb_done_cond, &g_cb_lock);
        }
        g_cb_unregistering[chn][index]--;
        pthread_mutex_unlock(&g_cb_lock);
        return 0;
    }
    pthread_mutex_lock(&g_cb_lock);
    if (g_cb_unregistering[chn][index] > 0) {
        pthread_mutex_unlock(&g_cb_lock);
        return -EBUSY;
    }
    g_Consumes[chn][index] = consume;
    g_pUserData[chn][index] = pUserData;
    pthread_mutex_unlock(&g_cb_lock);
    return 0;
}

void video_cb_invoke(VENC_CHN ch, void *pData, void *pCtx)
{
    if (ch < 0 || ch >= VENC_CHN_MAX) return;
    for (int i = 0; i < APP_DATA_COMSUMES_MAX; i++) {
        pthread_mutex_lock(&g_cb_lock);
        pfpDataConsumes fn = g_Consumes[ch][i];
        void *user_data = g_pUserData[ch][i];
        if (fn != NULL) g_cb_inflight[ch][i]++;
        pthread_mutex_unlock(&g_cb_lock);
        if (fn != NULL) {
            tls_in_video_cb = true;
            fn(pData, pCtx, user_data);
            tls_in_video_cb = false;
            pthread_mutex_lock(&g_cb_lock);
            g_cb_inflight[ch][i]--;
            if (g_cb_inflight[ch][i] == 0) pthread_cond_broadcast(&g_cb_done_cond);
            pthread_mutex_unlock(&g_cb_lock);
        }
    }
}

char* app_ipcam_Postfix_Get(PAYLOAD_TYPE_E enPayload)
{
    if (enPayload == PT_H264)
        return ".h264";
    else if (enPayload == PT_H265)
        return ".h265";
    else if (enPayload == PT_JPEG)
        return ".jpg";
    else if (enPayload == PT_MJPEG)
        return ".mjp";
    else {
        return NULL;
    }
}

static CVI_S32 app_ipcam_Venc_FrameLost_Set(VENC_CHN VencChn, APP_FRAMELOST_PARAM_S *pFrameLostCfg)
{
    VENC_FRAMELOST_S stFL, *pstFL = &stFL;

    APP_CHK_RET(CVI_VENC_GetFrameLostStrategy(VencChn, pstFL), "get FrameLost Strategy");

    pstFL->bFrmLostOpen = (pFrameLostCfg->frameLost) == 1 ? CVI_TRUE : CVI_FALSE;
    pstFL->enFrmLostMode = FRMLOST_PSKIP;
    pstFL->u32EncFrmGaps = pFrameLostCfg->frameLostGap;
    pstFL->u32FrmLostBpsThr = pFrameLostCfg->frameLostBspThr;

    APP_CHK_RET(CVI_VENC_SetFrameLostStrategy(VencChn, pstFL), "set FrameLost Strategy");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_H264Trans_Set(VENC_CHN VencChn)
{
    VENC_H264_TRANS_S h264Trans = { 0 };

    APP_H264_TRANS_PARAM_S stH264TransParam;
    memset(&stH264TransParam, 0, sizeof(APP_H264_TRANS_PARAM_S));
    APP_CHK_RET(CVI_VENC_GetH264Trans(VencChn, &h264Trans), "get H264 trans");
    stH264TransParam.h264ChromaQpOffset = 0;

    h264Trans.chroma_qp_index_offset = stH264TransParam.h264ChromaQpOffset;

    APP_CHK_RET(CVI_VENC_SetH264Trans(VencChn, &h264Trans), "set H264 trans");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_H264Entropy_Set(VENC_CHN VencChn, const APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    VENC_H264_ENTROPY_S h264Entropy = { 0 };
    switch (pstVencChnCfg->u32Profile) {
        case H264E_PROFILE_BASELINE:
            h264Entropy.u32EntropyEncModeI = H264E_ENTROPY_CAVLC;
            h264Entropy.u32EntropyEncModeP = H264E_ENTROPY_CAVLC;
            break;
        default:
            h264Entropy.u32EntropyEncModeI = H264E_ENTROPY_CABAC;
            h264Entropy.u32EntropyEncModeP = H264E_ENTROPY_CABAC;
            break;
    }

    APP_CHK_RET(CVI_VENC_SetH264Entropy(VencChn, &h264Entropy), "set H264 entropy");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_H264Vui_Set(VENC_CHN VencChn, const APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    VENC_H264_VUI_S h264Vui = { 0 };

    APP_H264_VUI_PARAM_S stH264VuiParam;
    memset(&stH264VuiParam, 0, sizeof(APP_H264_VUI_PARAM_S));
    APP_CHK_RET(CVI_VENC_GetH264Vui(VencChn, &h264Vui), "get H264 Vui");
    stH264VuiParam.aspectRatioInfoPresentFlag   = CVI_H26X_ASPECT_RATIO_INFO_PRESENT_FLAG_DEFAULT;
    stH264VuiParam.aspectRatioIdc               = CVI_H26X_ASPECT_RATIO_IDC_DEFAULT;
    stH264VuiParam.overscanInfoPresentFlag      = CVI_H26X_OVERSCAN_INFO_PRESENT_FLAG_DEFAULT;
    stH264VuiParam.overscanAppropriateFlag      = CVI_H26X_OVERSCAN_APPROPRIATE_FLAG_DEFAULT;
    stH264VuiParam.sarWidth                     = CVI_H26X_SAR_WIDTH_DEFAULT;
    stH264VuiParam.sarHeight                    = CVI_H26X_SAR_HEIGHT_DEFAULT;
    stH264VuiParam.fixedFrameRateFlag           = CVI_H264_FIXED_FRAME_RATE_FLAG_DEFAULT;
    stH264VuiParam.videoSignalTypePresentFlag   = CVI_H26X_VIDEO_SIGNAL_TYPE_PRESENT_FLAG_DEFAULT;
    stH264VuiParam.videoFormat                  = CVI_H26X_VIDEO_FORMAT_DEFAULT;
    stH264VuiParam.videoFullRangeFlag           = CVI_H26X_VIDEO_FULL_RANGE_FLAG_DEFAULT;
    stH264VuiParam.colourDescriptionPresentFlag = CVI_H26X_COLOUR_DESCRIPTION_PRESENT_FLAG_DEFAULT;
    stH264VuiParam.colourPrimaries              = CVI_H26X_COLOUR_PRIMARIES_DEFAULT;
    stH264VuiParam.transferCharacteristics      = CVI_H26X_TRANSFER_CHARACTERISTICS_DEFAULT;
    stH264VuiParam.matrixCoefficients           = CVI_H26X_MATRIX_COEFFICIENTS_DEFAULT;
    
    stH264VuiParam.timingInfoPresentFlag = 1;
    stH264VuiParam.numUnitsInTick = 1;

    h264Vui.stVuiAspectRatio.aspect_ratio_info_present_flag = stH264VuiParam.aspectRatioInfoPresentFlag;
    if (h264Vui.stVuiAspectRatio.aspect_ratio_info_present_flag) {
        h264Vui.stVuiAspectRatio.aspect_ratio_idc = stH264VuiParam.aspectRatioIdc;
        h264Vui.stVuiAspectRatio.sar_width = stH264VuiParam.sarWidth;
        h264Vui.stVuiAspectRatio.sar_height = stH264VuiParam.sarHeight;
    }

    h264Vui.stVuiAspectRatio.overscan_info_present_flag = stH264VuiParam.overscanInfoPresentFlag;
    if (h264Vui.stVuiAspectRatio.overscan_info_present_flag) {
        h264Vui.stVuiAspectRatio.overscan_appropriate_flag = stH264VuiParam.overscanAppropriateFlag;
    }

    h264Vui.stVuiTimeInfo.timing_info_present_flag = stH264VuiParam.timingInfoPresentFlag;
    if (h264Vui.stVuiTimeInfo.timing_info_present_flag) {
        h264Vui.stVuiTimeInfo.fixed_frame_rate_flag = stH264VuiParam.fixedFrameRateFlag;
        h264Vui.stVuiTimeInfo.num_units_in_tick = stH264VuiParam.numUnitsInTick;
        //264 fps = time_scale / (2 * num_units_in_tick) 
        h264Vui.stVuiTimeInfo.time_scale = pstVencChnCfg->u32DstFrameRate * 2 * stH264VuiParam.numUnitsInTick;
    }

    h264Vui.stVuiVideoSignal.video_signal_type_present_flag = stH264VuiParam.videoSignalTypePresentFlag;
    if (h264Vui.stVuiVideoSignal.video_signal_type_present_flag) {
        h264Vui.stVuiVideoSignal.video_format = stH264VuiParam.videoFormat;
        h264Vui.stVuiVideoSignal.video_full_range_flag = stH264VuiParam.videoFullRangeFlag;
        h264Vui.stVuiVideoSignal.colour_description_present_flag = stH264VuiParam.colourDescriptionPresentFlag;
        if (h264Vui.stVuiVideoSignal.colour_description_present_flag) {
            h264Vui.stVuiVideoSignal.colour_primaries = stH264VuiParam.colourPrimaries;
            h264Vui.stVuiVideoSignal.transfer_characteristics = stH264VuiParam.transferCharacteristics;
            h264Vui.stVuiVideoSignal.matrix_coefficients = stH264VuiParam.matrixCoefficients;
        }
    }

    APP_CHK_RET(CVI_VENC_SetH264Vui(VencChn, &h264Vui), "set H264 Vui");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_H265Trans_Set(VENC_CHN VencChn)
{
    VENC_H265_TRANS_S h265Trans = { 0 };

    APP_H265_TRANS_PARAM_S stH265TransParam;
    memset(&stH265TransParam, 0, sizeof(APP_H265_TRANS_PARAM_S));
    APP_CHK_RET(CVI_VENC_GetH265Trans(VencChn, &h265Trans), "get H265 Trans");
    stH265TransParam.h265CbQpOffset = 0;
    stH265TransParam.h265CrQpOffset = 0;

    h265Trans.cb_qp_offset = stH265TransParam.h265CbQpOffset;
    h265Trans.cr_qp_offset = stH265TransParam.h265CrQpOffset;

    APP_CHK_RET(CVI_VENC_SetH265Trans(VencChn, &h265Trans), "set H265 Trans");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_H265Vui_Set(VENC_CHN VencChn, const APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    VENC_H265_VUI_S h265Vui = { 0 };

    APP_H265_VUI_PARAM_S stH265VuiParam;
    memset(&stH265VuiParam, 0, sizeof(APP_H265_VUI_PARAM_S));
    APP_CHK_RET(CVI_VENC_GetH265Vui(VencChn, &h265Vui), "get H265 Vui");
    stH265VuiParam.aspectRatioInfoPresentFlag   = CVI_H26X_ASPECT_RATIO_INFO_PRESENT_FLAG_DEFAULT;
    stH265VuiParam.aspectRatioIdc               = CVI_H26X_ASPECT_RATIO_IDC_DEFAULT;
    stH265VuiParam.overscanInfoPresentFlag      = CVI_H26X_OVERSCAN_INFO_PRESENT_FLAG_DEFAULT;
    stH265VuiParam.overscanAppropriateFlag      = CVI_H26X_OVERSCAN_APPROPRIATE_FLAG_DEFAULT;
    stH265VuiParam.sarWidth                     = CVI_H26X_SAR_WIDTH_DEFAULT;
    stH265VuiParam.sarHeight                    = CVI_H26X_SAR_HEIGHT_DEFAULT;
    stH265VuiParam.videoSignalTypePresentFlag   = CVI_H26X_VIDEO_SIGNAL_TYPE_PRESENT_FLAG_DEFAULT;
    stH265VuiParam.videoFormat                  = CVI_H26X_VIDEO_FORMAT_DEFAULT;
    stH265VuiParam.videoFullRangeFlag           = CVI_H26X_VIDEO_FULL_RANGE_FLAG_DEFAULT;
    stH265VuiParam.colourDescriptionPresentFlag = CVI_H26X_COLOUR_DESCRIPTION_PRESENT_FLAG_DEFAULT;
    stH265VuiParam.colourPrimaries              = CVI_H26X_COLOUR_PRIMARIES_DEFAULT;
    stH265VuiParam.transferCharacteristics      = CVI_H26X_TRANSFER_CHARACTERISTICS_DEFAULT;
    stH265VuiParam.matrixCoefficients           = CVI_H26X_MATRIX_COEFFICIENTS_DEFAULT;

    stH265VuiParam.timingInfoPresentFlag = 1;
    stH265VuiParam.numUnitsInTick = 1;

    h265Vui.stVuiAspectRatio.aspect_ratio_info_present_flag = stH265VuiParam.aspectRatioInfoPresentFlag;
    if (h265Vui.stVuiAspectRatio.aspect_ratio_info_present_flag) {
        h265Vui.stVuiAspectRatio.aspect_ratio_idc = stH265VuiParam.aspectRatioIdc;
        h265Vui.stVuiAspectRatio.sar_width = stH265VuiParam.sarWidth;
        h265Vui.stVuiAspectRatio.sar_height = stH265VuiParam.sarHeight;
    }

    h265Vui.stVuiAspectRatio.overscan_info_present_flag = stH265VuiParam.overscanInfoPresentFlag;
    if (h265Vui.stVuiAspectRatio.overscan_info_present_flag) {
        h265Vui.stVuiAspectRatio.overscan_appropriate_flag = stH265VuiParam.overscanAppropriateFlag;
    }

    h265Vui.stVuiTimeInfo.timing_info_present_flag = stH265VuiParam.timingInfoPresentFlag;
    if (h265Vui.stVuiTimeInfo.timing_info_present_flag) {
        h265Vui.stVuiTimeInfo.num_units_in_tick = stH265VuiParam.numUnitsInTick;
        //265 fps = time_scale / num_units_in_tick
        h265Vui.stVuiTimeInfo.time_scale = pstVencChnCfg->u32DstFrameRate * stH265VuiParam.numUnitsInTick;
    }

    h265Vui.stVuiVideoSignal.video_signal_type_present_flag = stH265VuiParam.videoSignalTypePresentFlag;
    if (h265Vui.stVuiVideoSignal.video_signal_type_present_flag) {
        h265Vui.stVuiVideoSignal.video_format = stH265VuiParam.videoFormat;
        h265Vui.stVuiVideoSignal.video_full_range_flag = stH265VuiParam.videoFullRangeFlag;
        h265Vui.stVuiVideoSignal.colour_description_present_flag = stH265VuiParam.colourDescriptionPresentFlag;
        if (h265Vui.stVuiVideoSignal.colour_description_present_flag) {
            h265Vui.stVuiVideoSignal.colour_primaries = stH265VuiParam.colourPrimaries;
            h265Vui.stVuiVideoSignal.transfer_characteristics = stH265VuiParam.transferCharacteristics;
            h265Vui.stVuiVideoSignal.matrix_coefficients = stH265VuiParam.matrixCoefficients;
        }
    }

    APP_CHK_RET(CVI_VENC_SetH265Vui(VencChn, &h265Vui), "set H265 Vui");

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_Roi_Set(VENC_CHN vencChn, APP_VENC_ROI_CFG_S *pstRoiAttr)
{
    if (NULL == pstRoiAttr)
    {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "pstRoiAttr is NULL!\n");
        return CVI_FAILURE;
    }

    CVI_S32 ret;
    CVI_S32 i = 0;
    VENC_ROI_ATTR_S roiAttr;
    memset(&roiAttr, 0, sizeof(roiAttr));

    for (i = 0; i < MAX_NUM_ROI; i++)
    {
        if (vencChn == pstRoiAttr[i].VencChn)
        {
            ret = CVI_VENC_GetRoiAttr(vencChn, i, &roiAttr);
            if (ret != CVI_SUCCESS)
            {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "GetRoiAttr failed!\n");
                return CVI_FAILURE;
            }
            roiAttr.bEnable = pstRoiAttr[i].bEnable;
            roiAttr.bAbsQp = pstRoiAttr[i].bAbsQp;
            roiAttr.u32Index = i;
            roiAttr.s32Qp = pstRoiAttr[i].u32Qp;
            roiAttr.stRect.s32X = pstRoiAttr[i].u32X;
            roiAttr.stRect.s32Y = pstRoiAttr[i].u32Y;
            roiAttr.stRect.u32Width = pstRoiAttr[i].u32Width;
            roiAttr.stRect.u32Height = pstRoiAttr[i].u32Height;
            ret = CVI_VENC_SetRoiAttr(vencChn, &roiAttr);
            if (ret != CVI_SUCCESS)
            {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "SetRoiAttr failed!\n");
                return CVI_FAILURE;
            }
        }
    }

    return CVI_SUCCESS;
}

static CVI_S32 app_ipcam_Venc_Jpeg_Param_Set(VENC_CHN VencChn, APP_JPEG_CODEC_PARAM_S *pstJpegCodecCfg)
{
    VENC_JPEG_PARAM_S stJpegParam, *pstJpegParam = &stJpegParam;

    APP_CHK_RET(CVI_VENC_GetJpegParam(VencChn, pstJpegParam), "get jpeg param");

    if (pstJpegCodecCfg->quality <= 0)
        pstJpegCodecCfg->quality = 1;
    else if (pstJpegCodecCfg->quality >= 100)
        pstJpegCodecCfg->quality = 99;

    pstJpegParam->u32Qfactor = pstJpegCodecCfg->quality;
    pstJpegParam->u32MCUPerECS = pstJpegCodecCfg->MCUPerECS;

    APP_CHK_RET(CVI_VENC_SetJpegParam(VencChn, pstJpegParam), "set jpeg param");

    return CVI_SUCCESS;
}

static int app_ipcam_Venc_Chn_Attr_Set(VENC_ATTR_S *pstVencAttr, APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    pstVencAttr->enType = pstVencChnCfg->enType;
    pstVencAttr->u32MaxPicWidth = pstVencChnCfg->u32Width;
    pstVencAttr->u32MaxPicHeight = pstVencChnCfg->u32Height;
    pstVencAttr->u32PicWidth = pstVencChnCfg->u32Width;
    pstVencAttr->u32PicHeight = pstVencChnCfg->u32Height;
    pstVencAttr->u32Profile = pstVencChnCfg->u32Profile;
    pstVencAttr->bSingleCore = pstVencChnCfg->bSingleCore;
    pstVencAttr->bByFrame = CVI_TRUE;
    pstVencAttr->bEsBufQueueEn = CVI_TRUE;
    pstVencAttr->bIsoSendFrmEn = true;
    pstVencAttr->u32BufSize = pstVencChnCfg->u32StreamBufSize;

    APP_PROF_LOG_PRINT(LEVEL_TRACE,"enType=%d u32Profile=%d bSingleCore=%d\n",
        pstVencAttr->enType, pstVencAttr->u32Profile, pstVencAttr->bSingleCore);
    APP_PROF_LOG_PRINT(LEVEL_TRACE,"u32MaxPicWidth=%d u32MaxPicHeight=%d u32PicWidth=%d u32PicHeight=%d\n",
        pstVencAttr->u32MaxPicWidth, pstVencAttr->u32MaxPicHeight, pstVencAttr->u32PicWidth, pstVencAttr->u32PicHeight);

    /* Venc encode type validity check */
    if ((pstVencAttr->enType != PT_H265) && (pstVencAttr->enType != PT_H264) 
        && (pstVencAttr->enType != PT_JPEG) && (pstVencAttr->enType != PT_MJPEG)) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR,"encode type = %d invalid\n", pstVencAttr->enType);
        return CVI_FAILURE;
    }

    if (pstVencAttr->enType == PT_H264) {
        // pstVencAttr->stAttrH264e.bSingleLumaBuf = 1;
    }

    if (PT_JPEG == pstVencChnCfg->enType || PT_MJPEG == pstVencChnCfg->enType) {
        VENC_ATTR_JPEG_S *pstJpegAttr = &pstVencAttr->stAttrJpege;

        pstJpegAttr->bSupportDCF = CVI_FALSE;
        pstJpegAttr->stMPFCfg.u8LargeThumbNailNum = 0;
        pstJpegAttr->enReceiveMode = VENC_PIC_RECEIVE_SINGLE;
    }

    return CVI_SUCCESS;
}

static int app_ipcam_Venc_Gop_Attr_Set(VENC_GOP_ATTR_S *pstGopAttr, APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    VENC_GOP_MODE_E enGopMode = pstVencChnCfg->enGopMode;

    /* Venc gop mode validity check */
    if ((enGopMode != VENC_GOPMODE_NORMALP) && (enGopMode != VENC_GOPMODE_SMARTP) 
        && (enGopMode != VENC_GOPMODE_DUALP) && (enGopMode != VENC_GOPMODE_BIPREDB)) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR,"gop mode = %d invalid\n", enGopMode);
        return CVI_FAILURE;
    }

    switch (enGopMode) {
        case VENC_GOPMODE_NORMALP:
            pstGopAttr->stNormalP.s32IPQpDelta = pstVencChnCfg->unGopParam.stNormalP.s32IPQpDelta;

            APP_PROF_LOG_PRINT(LEVEL_TRACE,"stNormalP -> s32IPQpDelta=%d\n",
                pstGopAttr->stNormalP.s32IPQpDelta);
            break;
        case VENC_GOPMODE_SMARTP:
            pstGopAttr->stSmartP.s32BgQpDelta = pstVencChnCfg->unGopParam.stSmartP.s32BgQpDelta;
            pstGopAttr->stSmartP.s32ViQpDelta = pstVencChnCfg->unGopParam.stSmartP.s32ViQpDelta;
            pstGopAttr->stSmartP.u32BgInterval = pstVencChnCfg->unGopParam.stSmartP.u32BgInterval;

            APP_PROF_LOG_PRINT(LEVEL_TRACE,"stSmartP -> s32BgQpDelta=%d s32ViQpDelta=%d u32BgInterval=%d\n",
                pstGopAttr->stSmartP.s32BgQpDelta, pstGopAttr->stSmartP.s32ViQpDelta, pstGopAttr->stSmartP.u32BgInterval);
            break;

        case VENC_GOPMODE_DUALP:
            pstGopAttr->stDualP.s32IPQpDelta = pstVencChnCfg->unGopParam.stDualP.s32IPQpDelta;
            pstGopAttr->stDualP.s32SPQpDelta = pstVencChnCfg->unGopParam.stDualP.s32SPQpDelta;
            pstGopAttr->stDualP.u32SPInterval = pstVencChnCfg->unGopParam.stDualP.u32SPInterval;

            APP_PROF_LOG_PRINT(LEVEL_TRACE,"stDualP -> s32IPQpDelta=%d s32SPQpDelta=%d u32SPInterval=%d\n",
                pstGopAttr->stDualP.s32IPQpDelta, pstGopAttr->stDualP.s32SPQpDelta, pstGopAttr->stDualP.u32SPInterval);
            break;

        case VENC_GOPMODE_BIPREDB:
            pstGopAttr->stBipredB.s32BQpDelta = pstVencChnCfg->unGopParam.stBipredB.s32BQpDelta;
            pstGopAttr->stBipredB.s32IPQpDelta = pstVencChnCfg->unGopParam.stBipredB.s32IPQpDelta;
            pstGopAttr->stBipredB.u32BFrmNum = pstVencChnCfg->unGopParam.stBipredB.u32BFrmNum;

            APP_PROF_LOG_PRINT(LEVEL_TRACE,"stBipredB -> s32BQpDelta=%d s32IPQpDelta=%d u32BFrmNum=%d\n",
                pstGopAttr->stBipredB.s32BQpDelta, pstGopAttr->stBipredB.s32IPQpDelta, pstGopAttr->stBipredB.u32BFrmNum);
            break;

        default:
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"not support the gop mode !\n");
            return CVI_FAILURE;
    }

    pstGopAttr->enGopMode = enGopMode;
    if (PT_MJPEG == pstVencChnCfg->enType || PT_JPEG == pstVencChnCfg->enType) {
        pstGopAttr->enGopMode = VENC_GOPMODE_NORMALP;
        pstGopAttr->stNormalP.s32IPQpDelta = pstVencChnCfg->unGopParam.stNormalP.s32IPQpDelta;
    }

    return CVI_SUCCESS;
}

static int app_ipcam_Venc_Rc_Attr_Set(VENC_RC_ATTR_S *pstRCAttr, APP_VENC_CHN_CFG_S *pstVencChnCfg)
{
    int SrcFrmRate = pstVencChnCfg->u32SrcFrameRate;
    int DstFrmRate = pstVencChnCfg->u32DstFrameRate;
    int BitRate    = pstVencChnCfg->u32BitRate;
    int MaxBitrate = pstVencChnCfg->u32MaxBitRate;
    int StatTime   = pstVencChnCfg->statTime;
    int Gop        = pstVencChnCfg->u32Gop;
    int IQP        = pstVencChnCfg->u32IQp;
    int PQP        = pstVencChnCfg->u32PQp;

    /* Unbound channels are decimated in Thread_Streaming_Proc before SendFrame().
     * Configure RC for the frames actually submitted to the encoder.
     * Bound channels still require encoder-side FRC.
     */
    if (pstVencChnCfg->enBindMode == VENC_BIND_DISABLE &&
        DstFrmRate > 0 && SrcFrmRate > DstFrmRate) {
        SrcFrmRate = DstFrmRate;
    }

    APP_PROF_LOG_PRINT(LEVEL_TRACE,"RcMode=%d EncType=%d SrcFR=%d DstFR=%d\n", 
        pstVencChnCfg->enRcMode, pstVencChnCfg->enType, 
        SrcFrmRate, DstFrmRate);
    APP_PROF_LOG_PRINT(LEVEL_TRACE,"BR=%d MaxBR=%d statTime=%d gop=%d IQP=%d PQP=%d\n", 
        pstVencChnCfg->u32BitRate, pstVencChnCfg->u32MaxBitRate, 
        pstVencChnCfg->statTime, pstVencChnCfg->u32Gop, pstVencChnCfg->u32IQp, pstVencChnCfg->u32PQp);

    pstRCAttr->enRcMode = pstVencChnCfg->enRcMode;
    switch (pstVencChnCfg->enType) {
    case PT_H265: {
        if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265CBR) {
            VENC_H265_CBR_S *pstH265Cbr = &pstRCAttr->stH265Cbr;

            pstH265Cbr->u32Gop = Gop;
            pstH265Cbr->u32StatTime = StatTime;
            pstH265Cbr->u32SrcFrameRate = SrcFrmRate;
            pstH265Cbr->fr32DstFrameRate = DstFrmRate;
            pstH265Cbr->u32BitRate = BitRate;
            pstH265Cbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265FIXQP) {
            VENC_H265_FIXQP_S *pstH265FixQp = &pstRCAttr->stH265FixQp;

            pstH265FixQp->u32Gop = Gop;
            pstH265FixQp->u32SrcFrameRate = SrcFrmRate;
            pstH265FixQp->fr32DstFrameRate = DstFrmRate;
            pstH265FixQp->u32IQp = IQP;
            pstH265FixQp->u32PQp = PQP;
            pstH265FixQp->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265VBR) {
            VENC_H265_VBR_S *pstH265Vbr = &pstRCAttr->stH265Vbr;

            pstH265Vbr->u32Gop = Gop;
            pstH265Vbr->u32StatTime = StatTime;
            pstH265Vbr->u32SrcFrameRate = SrcFrmRate;
            pstH265Vbr->fr32DstFrameRate = DstFrmRate;
            pstH265Vbr->u32MaxBitRate = MaxBitrate;
            pstH265Vbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265AVBR) {
            VENC_H265_AVBR_S *pstH265AVbr = &pstRCAttr->stH265AVbr;

            pstH265AVbr->u32Gop = Gop;
            pstH265AVbr->u32StatTime = StatTime;
            pstH265AVbr->u32SrcFrameRate = SrcFrmRate;
            pstH265AVbr->fr32DstFrameRate = DstFrmRate;
            pstH265AVbr->u32MaxBitRate = MaxBitrate;
            pstH265AVbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265QVBR) {
            VENC_H265_QVBR_S *pstH265QVbr = &pstRCAttr->stH265QVbr;

            pstH265QVbr->u32Gop = Gop;
            pstH265QVbr->u32StatTime = StatTime;
            pstH265QVbr->u32SrcFrameRate = SrcFrmRate;
            pstH265QVbr->fr32DstFrameRate = DstFrmRate;
            pstH265QVbr->u32TargetBitRate = BitRate;
            pstH265QVbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H265QPMAP) {
            VENC_H265_QPMAP_S *pstH265QpMap = &pstRCAttr->stH265QpMap;

            pstH265QpMap->u32Gop = Gop;
            pstH265QpMap->u32StatTime = StatTime;
            pstH265QpMap->u32SrcFrameRate = SrcFrmRate;
            pstH265QpMap->fr32DstFrameRate = DstFrmRate;
            pstH265QpMap->enQpMapMode = VENC_RC_QPMAP_MODE_MEANQP;
            pstH265QpMap->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"VencChn(%d) enRcMode(%d) not support\n", pstVencChnCfg->VencChn, pstVencChnCfg->enRcMode);
            return CVI_FAILURE;
        }
    }
    break;
    case PT_H264: {
        if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264CBR) {
            VENC_H264_CBR_S *pstH264Cbr = &pstRCAttr->stH264Cbr;

            pstH264Cbr->u32Gop = Gop;
            pstH264Cbr->u32StatTime = StatTime;
            pstH264Cbr->u32SrcFrameRate = SrcFrmRate;
            pstH264Cbr->fr32DstFrameRate = DstFrmRate;
            pstH264Cbr->u32BitRate = BitRate;
            pstH264Cbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264FIXQP) {
            VENC_H264_FIXQP_S *pstH264FixQp = &pstRCAttr->stH264FixQp;

            pstH264FixQp->u32Gop = Gop;
            pstH264FixQp->u32SrcFrameRate = SrcFrmRate;
            pstH264FixQp->fr32DstFrameRate = DstFrmRate;
            pstH264FixQp->u32IQp = IQP;
            pstH264FixQp->u32PQp = PQP;
            pstH264FixQp->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264VBR) {
            VENC_H264_VBR_S *pstH264Vbr = &pstRCAttr->stH264Vbr;

            pstH264Vbr->u32Gop = Gop;
            pstH264Vbr->u32StatTime = StatTime;
            pstH264Vbr->u32SrcFrameRate = SrcFrmRate;
            pstH264Vbr->fr32DstFrameRate = DstFrmRate;
            pstH264Vbr->u32MaxBitRate = MaxBitrate;
            pstH264Vbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264AVBR) {
            VENC_H264_AVBR_S *pstH264AVbr = &pstRCAttr->stH264AVbr;

            pstH264AVbr->u32Gop = Gop;
            pstH264AVbr->u32StatTime = StatTime;
            pstH264AVbr->u32SrcFrameRate = SrcFrmRate;
            pstH264AVbr->fr32DstFrameRate = DstFrmRate;
            pstH264AVbr->u32MaxBitRate = MaxBitrate;
            pstH264AVbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264QVBR) {
            VENC_H264_QVBR_S *pstH264QVbr = &pstRCAttr->stH264QVbr;

            pstH264QVbr->u32Gop = Gop;
            pstH264QVbr->u32StatTime = StatTime;
            pstH264QVbr->u32SrcFrameRate = SrcFrmRate;
            pstH264QVbr->fr32DstFrameRate = DstFrmRate;
            pstH264QVbr->u32TargetBitRate = BitRate;
            pstH264QVbr->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_H264QPMAP) {
            VENC_H264_QPMAP_S *pstH264QpMap = &pstRCAttr->stH264QpMap;

            pstH264QpMap->u32Gop = Gop;
            pstH264QpMap->u32StatTime = StatTime;
            pstH264QpMap->u32SrcFrameRate = SrcFrmRate;
            pstH264QpMap->fr32DstFrameRate = DstFrmRate;
            pstH264QpMap->bVariFpsEn = (pstVencChnCfg->VencChn == 0) ? 0 : 1; //SBM unsupport
        } else {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"enRcMode(%d) not support\n", pstVencChnCfg->enRcMode);
            return CVI_FAILURE;
        }
    }
    break;
    case PT_MJPEG: {
        if (pstVencChnCfg->enRcMode == VENC_RC_MODE_MJPEGFIXQP) {
            VENC_MJPEG_FIXQP_S *pstMjpegeFixQp = &pstRCAttr->stMjpegFixQp;

            // 0 use old q-table for forward compatible.
            pstMjpegeFixQp->u32Qfactor = 0;
            pstMjpegeFixQp->u32SrcFrameRate = SrcFrmRate;
            pstMjpegeFixQp->fr32DstFrameRate = DstFrmRate;
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_MJPEGCBR) {
            VENC_MJPEG_CBR_S *pstMjpegeCbr = &pstRCAttr->stMjpegCbr;

            pstMjpegeCbr->u32StatTime = StatTime;
            pstMjpegeCbr->u32SrcFrameRate = SrcFrmRate;
            pstMjpegeCbr->fr32DstFrameRate = DstFrmRate;
            pstMjpegeCbr->u32BitRate = BitRate;
        } else if (pstVencChnCfg->enRcMode == VENC_RC_MODE_MJPEGVBR) {
            VENC_MJPEG_VBR_S *pstMjpegeVbr = &pstRCAttr->stMjpegVbr;

            pstMjpegeVbr->u32StatTime = StatTime;
            pstMjpegeVbr->u32SrcFrameRate = SrcFrmRate;
            pstMjpegeVbr->fr32DstFrameRate = DstFrmRate;
            pstMjpegeVbr->u32MaxBitRate = MaxBitrate;
        } else {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"cann't support other mode(%d) in this version!\n", pstVencChnCfg->enRcMode);
            return CVI_FAILURE;
        }
    }
    break;

    case PT_JPEG:
        break;

    default:
        APP_PROF_LOG_PRINT(LEVEL_ERROR,"cann't support this enType (%d) in this version!\n", pstVencChnCfg->enType);
        return CVI_ERR_VENC_NOT_SUPPORT;
    }

    return CVI_SUCCESS;
}

static void app_ipcam_Venc_Attr_Check(VENC_CHN_ATTR_S *pstVencChnAttr)
{
    if (pstVencChnAttr->stVencAttr.enType == PT_H264) {
        // pstVencChnAttr->stVencAttr.stAttrH264e.bSingleLumaBuf = 1;
    }

    if ((pstVencChnAttr->stGopAttr.enGopMode == VENC_GOPMODE_BIPREDB) &&
        (pstVencChnAttr->stVencAttr.enType == PT_H264)) {
        if (pstVencChnAttr->stVencAttr.u32Profile == 0) {
            pstVencChnAttr->stVencAttr.u32Profile = 1;
            APP_PROF_LOG_PRINT(LEVEL_WARN,"H.264 base not support BIPREDB, change to main\n");
        }
    }

    if ((pstVencChnAttr->stRcAttr.enRcMode == VENC_RC_MODE_H264QPMAP) ||
        (pstVencChnAttr->stRcAttr.enRcMode == VENC_RC_MODE_H265QPMAP)) {
        if (pstVencChnAttr->stGopAttr.enGopMode == VENC_GOPMODE_ADVSMARTP) {
            pstVencChnAttr->stGopAttr.enGopMode = VENC_GOPMODE_SMARTP;
            APP_PROF_LOG_PRINT(LEVEL_WARN,"advsmartp not support QPMAP, so change gopmode to smartp!\n");
        }
    }

    if ((pstVencChnAttr->stGopAttr.enGopMode == VENC_GOPMODE_BIPREDB) &&
        (pstVencChnAttr->stVencAttr.enType == PT_H264)) {
        if (pstVencChnAttr->stVencAttr.u32Profile == 0) {
            pstVencChnAttr->stVencAttr.u32Profile = 1;
            APP_PROF_LOG_PRINT(LEVEL_WARN,"H.264 base not support BIPREDB, change to main\n");
        }
    }
    if ((pstVencChnAttr->stRcAttr.enRcMode == VENC_RC_MODE_H264QPMAP) ||
        (pstVencChnAttr->stRcAttr.enRcMode == VENC_RC_MODE_H265QPMAP)) {
        if (pstVencChnAttr->stGopAttr.enGopMode == VENC_GOPMODE_ADVSMARTP) {
            pstVencChnAttr->stGopAttr.enGopMode = VENC_GOPMODE_SMARTP;
            APP_PROF_LOG_PRINT(LEVEL_WARN,"advsmartp not support QPMAP, so change gopmode to smartp!\n");
        }
    }
}

static int app_ipcam_Venc_Rc_Param_Set(
    VENC_CHN VencChn,
    PAYLOAD_TYPE_E enCodecType,
    VENC_RC_MODE_E enRcMode,
    APP_RC_PARAM_S *pstRcParamCfg)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    VENC_RC_PARAM_S stRcParam, *pstRcParam = &stRcParam;

    s32Ret = CVI_VENC_GetRcParam(VencChn, pstRcParam);
    if (s32Ret != CVI_SUCCESS) {
        CVI_VENC_ERR("GetRcParam, 0x%X\n", s32Ret);
        return s32Ret;
    }

    CVI_U32 u32MaxIprop          = pstRcParamCfg->u32MaxIprop;
    CVI_U32 u32MinIprop          = pstRcParamCfg->u32MinIprop;
    CVI_U32 u32MaxQp             = pstRcParamCfg->u32MaxQp;
    CVI_U32 u32MinQp             = pstRcParamCfg->u32MinQp;
    CVI_U32 u32MaxIQp            = pstRcParamCfg->u32MaxIQp;
    CVI_U32 u32MinIQp            = pstRcParamCfg->u32MinIQp;
    CVI_S32 s32ChangePos         = pstRcParamCfg->s32ChangePos;
    CVI_S32 s32MinStillPercent   = pstRcParamCfg->s32MinStillPercent;
    CVI_U32 u32MaxStillQP        = pstRcParamCfg->u32MaxStillQP;
    CVI_U32 u32MotionSensitivity = pstRcParamCfg->u32MotionSensitivity;
    CVI_S32 s32AvbrFrmLostOpen   = pstRcParamCfg->s32AvbrFrmLostOpen;
    CVI_S32 s32AvbrFrmGap        = pstRcParamCfg->s32AvbrFrmGap;
    CVI_S32 s32AvbrPureStillThr  = pstRcParamCfg->s32AvbrPureStillThr;

    CVI_U32 u32ThrdLv            = pstRcParamCfg->u32ThrdLv;
    CVI_S32 s32FirstFrameStartQp = pstRcParamCfg->s32FirstFrameStartQp;
    CVI_S32 s32InitialDelay      = pstRcParamCfg->s32InitialDelay;

    APP_PROF_LOG_PRINT(LEVEL_TRACE,"MaxIprop=%d MinIprop=%d MaxQp=%d MinQp=%d MaxIQp=%d MinIQp=%d\n",
        u32MaxIprop, u32MinIprop, u32MaxQp, u32MinQp, u32MaxIQp, u32MinIQp);
    APP_PROF_LOG_PRINT(LEVEL_TRACE,"ChangePos=%d MinStillPercent=%d MaxStillQP=%d MotionSensitivity=%d AvbrFrmLostOpen=%d\n",
        s32ChangePos, s32MinStillPercent, u32MaxStillQP, u32MotionSensitivity, s32AvbrFrmLostOpen);
    APP_PROF_LOG_PRINT(LEVEL_TRACE,"AvbrFrmGap=%d AvbrPureStillThr=%d ThrdLv=%d FirstFrameStartQp=%d InitialDelay=%d\n",
        s32AvbrFrmGap, s32AvbrPureStillThr, u32ThrdLv, s32FirstFrameStartQp, s32InitialDelay);

    pstRcParam->u32ThrdLv = u32ThrdLv;
    pstRcParam->s32FirstFrameStartQp = s32FirstFrameStartQp;
    pstRcParam->s32InitialDelay = s32InitialDelay;

    switch (enCodecType) {
    case PT_H265: {
        if (enRcMode == VENC_RC_MODE_H265CBR) {
            pstRcParam->stParamH265Cbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH265Cbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH265Cbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH265Cbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH265Cbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH265Cbr.u32MinQp = u32MinQp;
        } else if (enRcMode == VENC_RC_MODE_H265VBR) {
            pstRcParam->stParamH265Vbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH265Vbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH265Vbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH265Vbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH265Vbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH265Vbr.u32MinQp = u32MinQp;
            pstRcParam->stParamH265Vbr.s32ChangePos = s32ChangePos;
        } else if (enRcMode == VENC_RC_MODE_H265AVBR) {
            pstRcParam->stParamH265AVbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH265AVbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH265AVbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH265AVbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH265AVbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH265AVbr.u32MinQp = u32MinQp;
            pstRcParam->stParamH265AVbr.s32ChangePos = s32ChangePos;
            pstRcParam->stParamH265AVbr.s32MinStillPercent = s32MinStillPercent;
            pstRcParam->stParamH265AVbr.u32MaxStillQP = u32MaxStillQP;
            pstRcParam->stParamH265AVbr.u32MotionSensitivity = u32MotionSensitivity;
            pstRcParam->stParamH265AVbr.s32AvbrFrmLostOpen = s32AvbrFrmLostOpen;
            pstRcParam->stParamH265AVbr.s32AvbrFrmGap = s32AvbrFrmGap;
            pstRcParam->stParamH265AVbr.s32AvbrPureStillThr = s32AvbrPureStillThr;
        } else {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"enRcMode(%d) not support\n", enRcMode);
            return CVI_FAILURE;
        }
    }
    break;
    case PT_H264: {
        if (enRcMode == VENC_RC_MODE_H264CBR) {
            pstRcParam->stParamH264Cbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH264Cbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH264Cbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH264Cbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH264Cbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH264Cbr.u32MinQp = u32MinQp;
        } else if (enRcMode == VENC_RC_MODE_H264VBR) {
            pstRcParam->stParamH264Vbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH264Vbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH264Vbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH264Vbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH264Vbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH264Vbr.u32MinQp = u32MinQp;
            pstRcParam->stParamH264Vbr.s32ChangePos = s32ChangePos;
        } else if (enRcMode == VENC_RC_MODE_H264AVBR) {
            pstRcParam->stParamH264AVbr.u32MaxIprop = u32MaxIprop;
            pstRcParam->stParamH264AVbr.u32MinIprop = u32MinIprop;
            pstRcParam->stParamH264AVbr.u32MaxIQp = u32MaxIQp;
            pstRcParam->stParamH264AVbr.u32MinIQp = u32MinIQp;
            pstRcParam->stParamH264AVbr.u32MaxQp = u32MaxQp;
            pstRcParam->stParamH264AVbr.u32MinQp = u32MinQp;
            pstRcParam->stParamH264AVbr.s32ChangePos = s32ChangePos;
            pstRcParam->stParamH264AVbr.s32MinStillPercent = s32MinStillPercent;
            pstRcParam->stParamH264AVbr.u32MaxStillQP = u32MaxStillQP;
            pstRcParam->stParamH264AVbr.u32MotionSensitivity = u32MotionSensitivity;
            pstRcParam->stParamH264AVbr.s32AvbrFrmLostOpen = s32AvbrFrmLostOpen;
            pstRcParam->stParamH264AVbr.s32AvbrFrmGap = s32AvbrFrmGap;
            pstRcParam->stParamH264AVbr.s32AvbrPureStillThr = s32AvbrPureStillThr;
        } else {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"enRcMode(%d) not support\n", enRcMode);
            return CVI_FAILURE;
        }
    }
    break;
    default:
        APP_PROF_LOG_PRINT(LEVEL_ERROR,"cann't support this enType (%d) in this version!\n", enCodecType);
        return CVI_ERR_VENC_NOT_SUPPORT;
    }

    s32Ret = CVI_VENC_SetRcParam(VencChn, pstRcParam);
    if (s32Ret != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "SetRcParam, 0x%X\n", s32Ret);
        return s32Ret;
    }

    return CVI_SUCCESS;
}

static void _Data_Handle(void* pData, void* pArgs)
{
    APP_DATA_CTX_S* pDataCtx = (APP_DATA_CTX_S*)pArgs;
    APP_DATA_PARAM_S* pstDataParam = &pDataCtx->stDataParam;
    APP_VENC_CHN_CFG_S *pstVencChnCfg = (APP_VENC_CHN_CFG_S *)pstDataParam->pParam;
    video_cb_invoke(pstVencChnCfg->VencChn, pData, pArgs);
}

static CVI_S32 _Data_Save(void **dst, void *src)
{
    if(dst == NULL || src == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "dst or src is NULL\n");
        return CVI_FAILURE;
    }

    CVI_U32 i = 0;
    VENC_STREAM_S *psrc = (VENC_STREAM_S *)src;
    VENC_STREAM_S *pdst = (VENC_STREAM_S *)malloc(sizeof(VENC_STREAM_S));
    if(pdst == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "pdst malloc failded\n");
        return CVI_FAILURE;
    }
    memcpy(pdst, psrc, sizeof(VENC_STREAM_S));
    pdst->pstPack = (VENC_PACK_S *)malloc(sizeof(VENC_PACK_S) * psrc->u32PackCount);
    if(pdst->pstPack == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "pdst->pstPack malloc failded\n");
        goto EXIT1;
    }
    memset(pdst->pstPack, 0, sizeof(VENC_PACK_S) * psrc->u32PackCount);
    for(i = 0; i < psrc->u32PackCount; i++) {
        memcpy(&pdst->pstPack[i], &psrc->pstPack[i], sizeof(VENC_PACK_S));
        pdst->pstPack[i].pu8Addr = (CVI_U8 *)malloc(psrc->pstPack[i].u32Len);
        if(!pdst->pstPack[i].pu8Addr) {
            goto EXIT2;
        }
        memcpy(pdst->pstPack[i].pu8Addr, psrc->pstPack[i].pu8Addr, psrc->pstPack[i].u32Len);
    }

    *dst = (void *)pdst;

    return CVI_SUCCESS;

EXIT2:
    if(pdst->pstPack) {
        for(i = 0;i < psrc->u32PackCount; i++) {
            if(pdst->pstPack[i].pu8Addr) {
                free(pdst->pstPack[i].pu8Addr);
            }
        }
        free(pdst->pstPack);
    }

EXIT1:
    free(pdst);

    return CVI_FAILURE;
}

static CVI_S32 _Data_Free(void **src)
{
    if(src == NULL || *src == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "src is NULL\n");
        return CVI_FAILURE;
    }

    VENC_STREAM_S *psrc = NULL;
    psrc = (VENC_STREAM_S *)*src;

    if(psrc->pstPack) {
        for(CVI_U32 i = 0; i < psrc->u32PackCount; i++) {
            if(psrc->pstPack[i].pu8Addr) {
                free(psrc->pstPack[i].pu8Addr);
            }
        }
        free(psrc->pstPack);
    }
    if(psrc) {
        free(psrc);
    }

    return CVI_SUCCESS;
}

static void venc_release_held_frame(VENC_CHN VencChn, CVI_S32 vpssGrp, CVI_S32 vpssChn,
                                    VIDEO_FRAME_INFO_S *frame, bool *held)
{
    if (!*held) return;
    CVI_S32 rc = CVI_VPSS_ReleaseChnFrame(vpssGrp, vpssChn, frame);
    *held = false;
    if (rc != CVI_SUCCESS) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "vpss release Chn(%d,%d) frame failed: %#x\n", vpssGrp, vpssChn, rc);
        atomic_store(&g_rt.venc[VencChn].frame_release_uncertain, true);
    }
}

static void* Thread_Streaming_Proc(void* pArgs)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    APP_VENC_CHN_CFG_S* pastVencChnCfg = (APP_VENC_CHN_CFG_S*)pArgs;
    VENC_CHN VencChn = pastVencChnCfg->VencChn;
    CVI_S32 vpssGrp = pastVencChnCfg->VpssGrp;
    CVI_S32 vpssChn = pastVencChnCfg->VpssChn;
    CVI_S32 iTime = GetCurTimeInMsec();
    venc_chn_runtime_t *rt = &g_rt.venc[VencChn];
    void *exit_status = (CVI_VOID *)CVI_SUCCESS;

    CVI_CHAR TaskName[64] = { '\0' };
    sprintf(TaskName, "Thread_Venc%d_Proc", VencChn);
    prctl(PR_SET_NAME, TaskName, 0, 0, 0);
    APP_PROF_LOG_PRINT(LEVEL_INFO, "Venc channel_%d start running\n", VencChn);

    VIDEO_FRAME_INFO_S stVpssFrame = { 0 };
    bool bFrameHeld = false; // VPSS frame acquired, not yet released

    // allocated once and reused: GetStream fills it every frame
    VENC_PACK_S *pstPacks = (VENC_PACK_S *)malloc(sizeof(VENC_PACK_S) * H26X_MAX_NUM_PACKS);
    if (pstPacks == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "streaming malloc memory failed!\n");
        exit_status = (CVI_VOID *)CVI_FAILURE;
        goto EXIT_WORKER;
    }

    const int src_fps = (int)pastVencChnCfg->u32SrcFrameRate;
    const int dst_fps = (int)pastVencChnCfg->u32DstFrameRate;
    const bool gate_frames =
        src_fps > 0 && dst_fps > 0 && dst_fps < src_fps;

    /* Preserve the first frame, then maintain the nominal dst/src ratio. */
    CVI_U64 frame_credit = gate_frames ? src_fps - dst_fps : 0;

    while (!atomic_load(&rt->stop_req)) {
        // a frame from the previous iteration (left held by select timeout /
        // EINTR continues) must be released before acquiring a new one,
        // otherwise VB blocks leak until the pool is exhausted
        venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
        stVpssFrame = (VIDEO_FRAME_INFO_S){ 0 };

        if (pastVencChnCfg->enBindMode == VENC_BIND_DISABLE) {
            if (CVI_VPSS_GetChnFrame(vpssGrp, vpssChn, &stVpssFrame, 3000) != CVI_SUCCESS) {
                continue;
            }
            bFrameHeld = true;
            APP_PROF_LOG_PRINT(LEVEL_DEBUG, "VencChn-%d Get Frame takes %u ms \n", VencChn, (GetCurTimeInMsec() - iTime));
            iTime = GetCurTimeInMsec();

            /* Drop before raw delivery or encoding. Never wait for encoder
             * output from an input intentionally discarded here.
             */
            if (gate_frames) {
                frame_credit += dst_fps;
                if (frame_credit < (CVI_U64)src_fps) {
                    venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
                    continue;
                }
                frame_credit -= src_fps;
            }

            if (pastVencChnCfg->no_need_venc) {
                video_cb_invoke(VencChn, &stVpssFrame, pastVencChnCfg);
                venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
                continue;
            } else if ((s32Ret = CVI_VENC_SendFrame(VencChn, &stVpssFrame, 3000)) != CVI_SUCCESS) { /* takes 0~1ms */
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "Venc send frame failed with %#x\n", s32Ret);
                venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
                continue;
            }
        }

        // vencFd
        CVI_S32 vencFd = CVI_VENC_GetFd(VencChn);
        if (vencFd <= 0) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VENC_GetFd failed with%#x!\n", vencFd);
            exit_status = (CVI_VOID *)CVI_FAILURE;
            goto EXIT_WORKER;
        }
        fd_set readFds;
        FD_ZERO(&readFds);
        FD_SET(vencFd, &readFds);

        struct timeval timeoutVal;
        timeoutVal.tv_sec = 0;
        timeoutVal.tv_usec = 80 * 1000;
        iTime = GetCurTimeInMsec();
        s32Ret = select(vencFd + 1, &readFds, NULL, NULL, &timeoutVal);
        if (s32Ret < 0) {
            if (errno == EINTR)
                continue;
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "VencChn(%d) select failed!\n", VencChn);
            exit_status = (CVI_VOID *)CVI_FAILURE;
            goto EXIT_WORKER;
        } else if (s32Ret == 0) {
            APP_PROF_LOG_PRINT(LEVEL_DEBUG, "VencChn(%d) select timeout %u ms \n",
                VencChn, (GetCurTimeInMsec() - iTime));
            continue;
        }

        // get stream
        VENC_STREAM_S stStream = { 0 };
        stStream.pstPack = pstPacks;

        ISP_EXP_INFO_S stExpInfo;
        memset(&stExpInfo, 0, sizeof(stExpInfo));
        CVI_S32 timeout = 2000;
        if (CVI_ISP_QueryExposureInfo(0, &stExpInfo) == CVI_SUCCESS) {
            CVI_U32 fps_int = stExpInfo.u32Fps / 100; // u32Fps = fps * 100
            if (fps_int > 0) timeout = (1000 * 2) / (CVI_S32)fps_int;
        }
        s32Ret = CVI_VENC_GetStream(VencChn, &stStream, timeout);
        if (pastVencChnCfg->enBindMode == VENC_BIND_DISABLE) {
            venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
        }
        if (s32Ret != CVI_SUCCESS || (0 == stStream.u32PackCount)) {
            APP_PROF_LOG_PRINT(LEVEL_WARN, "CVI_VENC_GetStream, VencChn(%d) cnt(%d), s32Ret = 0x%X timeout:%d %d\n",
                VencChn, stStream.u32PackCount, s32Ret, timeout, stExpInfo.u32Fps);
            goto CONTINUE;
        }

        if ((1 == stStream.u32PackCount) && (stStream.pstPack[0].u32Len > P_MAX_SIZE)) {
            APP_PROF_LOG_PRINT(LEVEL_WARN, "CVI_VENC_GetStream, VencChn(%d) p oversize:%d\n",
                VencChn, stStream.pstPack[0].u32Len);
        } else {
            /* save streaming to LinkList and proc it in another thread */
            s32Ret = app_ipcam_LList_Data_Push(&stStream, g_pDataCtx[VencChn]);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "Venc %d streaming push linklist failed!\n", VencChn);
            }
        }

        s32Ret = CVI_VENC_ReleaseStream(VencChn, &stStream);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_VENC_ReleaseStream, s32Ret = %d\n", s32Ret);
            goto CONTINUE;
        }

    CONTINUE:;
    }

EXIT_WORKER:
    if (!atomic_load(&rt->stop_req)) {
        atomic_store(&rt->worker_exited_early, true);
    }
    venc_release_held_frame(VencChn, vpssGrp, vpssChn, &stVpssFrame, &bFrameHeld);
    free(pstPacks);

    return exit_status;
}

static void app_ipcam_VencRemap(void)
{
    APP_PROF_LOG_PRINT(LEVEL_INFO, "[%s](%d) Enter +\n", __func__, __LINE__);
    system("echo 1 > /sys/module/cvi_vc_driver/parameters/addrRemapEn");
    system("echo 256 > /sys/module/cvi_vc_driver/parameters/ARExtraLine");
    system("echo 1 > /sys/module/cvi_vc_driver/parameters/ARMode");
    APP_PROF_LOG_PRINT(LEVEL_INFO, "[%s](%d) Exit -\n", __func__, __LINE__);
}

bool video_venc_is_empty(void)
{
    for (int ch = 0; ch < VENC_CHN_MAX; ch++) {
        const venc_chn_runtime_t *rt = &g_rt.venc[ch];
        if (rt->created || rt->llist_inited || rt->recv_started ||
            rt->chn_bound || rt->thread_joinable || rt->thread_join_failed ||
            rt->llist_join_failed || atomic_load(&rt->frame_release_uncertain)) {
            return false;
        }
    }
    return true;
}

bool video_venc_blocks_vpss_grp(VPSS_GRP grp)
{
    for (VENC_CHN ch = 0; ch < VENC_CHN_MAX; ch++) {
        const venc_chn_runtime_t *rt = &g_rt.venc[ch];
        if (rt->chn_bound &&
            rt->bind_src.enModId == CVI_ID_VPSS &&
            rt->bind_src.s32DevId == (CVI_S32)grp) {
            return true;
        }
        if ((rt->thread_joinable || rt->thread_join_failed || rt->llist_join_failed ||
             rt->recv_started || rt->created ||
             atomic_load(&rt->frame_release_uncertain)) &&
            rt->vpss_grp == grp) {
            return true;
        }
    }
    return false;
}

bool video_venc_any_worker_exited_early(void)
{
    for (int ch = 0; ch < VENC_CHN_MAX; ch++) {
        if (atomic_load(&g_rt.venc[ch].worker_exited_early)) return true;
    }
    return false;
}

static int venc_validate_vpss_source(const APP_VENC_CHN_CFG_S *cfg)
{
    if (cfg->VpssGrp >= CVI_MAX_VPSS_GRP || cfg->VpssChn >= VPSS_MAX_PHY_CHN_NUM) {
        return -EINVAL;
    }
    const vpss_grp_runtime_t *vpss = &g_rt.vpss[cfg->VpssGrp];
    if (vpss->stage != VPSS_GRP_STARTED && vpss->stage != VPSS_GRP_BOUND) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "VENC(%d) VPSS grp %u not active (stage=%d)\n",
                           cfg->VencChn, cfg->VpssGrp, vpss->stage);
        return -EINVAL;
    }
    vpss_chn_stage_t chn_stage = vpss->chn_stage[cfg->VpssChn];
    if (chn_stage != VPSS_CHN_ENABLED && chn_stage != VPSS_CHN_VB_ATTACHED) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "VENC(%d) VPSS(%u,%u) chn not enabled (stage=%d)\n",
                           cfg->VencChn, cfg->VpssGrp, cfg->VpssChn, chn_stage);
        return -EINVAL;
    }
    if (cfg->enBindMode != VENC_BIND_DISABLE) {
        if (cfg->astChn[0].enModId != CVI_ID_VPSS ||
            cfg->astChn[0].s32DevId != (CVI_S32)cfg->VpssGrp ||
            cfg->astChn[0].s32ChnId < 0 ||
            cfg->astChn[0].s32ChnId >= VPSS_MAX_PHY_CHN_NUM ||
            cfg->astChn[1].enModId != CVI_ID_VENC ||
            cfg->astChn[1].s32ChnId != cfg->VencChn) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "VENC(%d) invalid bind endpoints\n", cfg->VencChn);
            return -EINVAL;
        }
        vpss_chn_stage_t bind_chn = vpss->chn_stage[cfg->astChn[0].s32ChnId];
        if (bind_chn != VPSS_CHN_ENABLED && bind_chn != VPSS_CHN_VB_ATTACHED) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "VENC(%d) bind VPSS(%d,%d) chn not enabled\n",
                               cfg->VencChn, cfg->astChn[0].s32DevId, cfg->astChn[0].s32ChnId);
            return -EINVAL;
        }
    }
    return 0;
}

int video_venc_init_locked(APP_VENC_CHN_E VencIdx)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    CVI_BOOL bSBMEnable = g_rt.snap.sys.bSBMEnable;
    APP_PARAM_VENC_CTX_S *g_pstVencCtx = &g_rt.snap.venc;
    CVI_S32 iTime;

    APP_PROF_LOG_PRINT(LEVEL_INFO, "Ven init ------------------> start \n");
    
    static pthread_once_t venc_remap_once = PTHREAD_ONCE_INIT;
    pthread_once(&venc_remap_once, app_ipcam_VencRemap);

    int chn_cnt = g_pstVencCtx->s32VencChnCnt;
    if (chn_cnt < 0 || chn_cnt > VENC_CHN_MAX) return -EINVAL;

    bool seen[VENC_CHN_MAX] = {false};
    for (VENC_CHN s32ChnIdx = 0; s32ChnIdx < chn_cnt; s32ChnIdx++) {
        const APP_VENC_CHN_CFG_S *cfg = &g_pstVencCtx->astVencChnCfg[s32ChnIdx];
        if (!cfg->bEnable || !((VencIdx >> s32ChnIdx) & 0x01)) {
            continue;
        }
        VENC_CHN ch = cfg->VencChn;
        if (ch < 0 || ch >= VENC_CHN_MAX || seen[ch]) {
            return -EINVAL;
        }
        seen[ch] = true;
        int src_rc = venc_validate_vpss_source(cfg);
        if (src_rc != 0) {
            return src_rc;
        }
        const venc_chn_runtime_t *rt = &g_rt.venc[ch];
        if (rt->created || rt->llist_inited || rt->recv_started ||
            rt->chn_bound || rt->thread_joinable || rt->thread_join_failed ||
            rt->llist_join_failed || atomic_load(&rt->frame_release_uncertain)) {
            return -EBUSY;
        }
    }

    for (VENC_CHN s32ChnIdx = 0; s32ChnIdx < chn_cnt; s32ChnIdx++) {
        APP_VENC_CHN_CFG_S *pstVencChnCfg = &g_pstVencCtx->astVencChnCfg[s32ChnIdx];
        APP_VENC_ROI_CFG_S *pstVencRoiCfg = g_pstVencCtx->astRoiCfg;
        VENC_CHN VencChn = pstVencChnCfg->VencChn;
        if (!pstVencChnCfg->bEnable)
            continue;

        if (!((VencIdx >> s32ChnIdx) & 0x01))
            continue;

        venc_chn_runtime_t *rt = &g_rt.venc[VencChn];
        rt->slot_idx = s32ChnIdx;
        rt->vpss_grp = pstVencChnCfg->VpssGrp;
        rt->bind_src = pstVencChnCfg->astChn[0];
        rt->bind_dst = pstVencChnCfg->astChn[1];

        APP_PROF_LOG_PRINT(LEVEL_TRACE, "Ven_%d init info\n", VencChn);
        APP_PROF_LOG_PRINT(LEVEL_TRACE, "VpssGrp=%d VpssChn=%d size_W=%d size_H=%d CodecType=%d save_path=%s\n", 
            pstVencChnCfg->VpssGrp, pstVencChnCfg->VpssChn, pstVencChnCfg->u32Width, pstVencChnCfg->u32Height,
            pstVencChnCfg->enType, pstVencChnCfg->SavePath);

        PAYLOAD_TYPE_E enCodecType = pstVencChnCfg->enType;
        VENC_CHN_ATTR_S stVencChnAttr, *pstVencChnAttr = &stVencChnAttr;
        memset(&stVencChnAttr, 0, sizeof(stVencChnAttr));

        s32Ret = app_ipcam_Venc_Chn_Attr_Set(&pstVencChnAttr->stVencAttr, pstVencChnCfg);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"media_venc_set_attr [%d] failed with 0x%x\n", VencChn, s32Ret);
            return s32Ret;
        }

        s32Ret = app_ipcam_Venc_Gop_Attr_Set(&pstVencChnAttr->stGopAttr, pstVencChnCfg);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"media_venc_set_gop [%d] failed with 0x%x\n", VencChn, s32Ret);
            return s32Ret;
        }

        s32Ret = app_ipcam_Venc_Rc_Attr_Set(&pstVencChnAttr->stRcAttr, pstVencChnCfg);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"media_venc_set_rc_attr [%d] failed with 0x%x\n", VencChn, s32Ret);
            return s32Ret;
        }

        app_ipcam_Venc_Attr_Check(pstVencChnAttr);

        APP_PROF_LOG_PRINT(LEVEL_DEBUG,"u32Profile [%d]\n", pstVencChnAttr->stVencAttr.u32Profile);

        iTime = GetCurTimeInMsec();
        s32Ret = CVI_VENC_CreateChn(VencChn, pstVencChnAttr);
        if (s32Ret != CVI_SUCCESS) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR,"CVI_VENC_CreateChn [%d] failed with 0x%x\n", VencChn, s32Ret);
            return s32Ret;
        }
        rt->created = true;
        APP_PROF_LOG_PRINT(LEVEL_WARN, "venc_%d CVI_VENC_CreateChn takes %u ms \n", VencChn, (GetCurTimeInMsec() - iTime));

        if ((enCodecType == PT_H265) || (enCodecType == PT_H264)) {
            if (enCodecType == PT_H264)
            {
                if ((s32Ret = app_ipcam_Venc_H264Entropy_Set(VencChn, pstVencChnCfg)) != CVI_SUCCESS) return s32Ret;
                if ((s32Ret = app_ipcam_Venc_H264Trans_Set(VencChn)) != CVI_SUCCESS) return s32Ret;
                if ((s32Ret = app_ipcam_Venc_H264Vui_Set(VencChn, pstVencChnCfg)) != CVI_SUCCESS) return s32Ret;
                if ((s32Ret = app_ipcam_Venc_Roi_Set(VencChn, pstVencRoiCfg)) != CVI_SUCCESS) return s32Ret;
            } else {
                if ((s32Ret = app_ipcam_Venc_H265Trans_Set(VencChn)) != CVI_SUCCESS) return s32Ret;
                if ((s32Ret = app_ipcam_Venc_H265Vui_Set(VencChn, pstVencChnCfg)) != CVI_SUCCESS) return s32Ret;
            }
            if ((s32Ret = app_ipcam_Venc_Rc_Param_Set(VencChn, enCodecType, pstVencChnCfg->enRcMode, &pstVencChnCfg->stRcParam)) != CVI_SUCCESS) return s32Ret;
            if ((s32Ret = app_ipcam_Venc_FrameLost_Set(VencChn, &pstVencChnCfg->stFrameLostCtrl)) != CVI_SUCCESS) return s32Ret;
        } else if (enCodecType == PT_JPEG) {
            if ((s32Ret = app_ipcam_Venc_Jpeg_Param_Set(VencChn, &pstVencChnCfg->stJpegCodecParam)) != CVI_SUCCESS) return s32Ret;
        }

        if ((!bSBMEnable && pstVencChnCfg->enBindMode != VENC_BIND_DISABLE) ||
            (bSBMEnable && s32ChnIdx != 0 && pstVencChnCfg->enBindMode != VENC_BIND_DISABLE)) {
            s32Ret = CVI_SYS_Bind(&pstVencChnCfg->astChn[0], &pstVencChnCfg->astChn[1]);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_Bind failed with %#x\n", s32Ret);
                return s32Ret;
            }
            rt->chn_bound = true;
        }

        { // init LList
            APP_DATA_PARAM_S stDataParam = {0};
            stDataParam.pParam = pstVencChnCfg;
            stDataParam.fpDataSave = _Data_Save;
            stDataParam.fpDataFree = _Data_Free;
            stDataParam.fpDataHandle = _Data_Handle;
            s32Ret = app_ipcam_LList_Data_Init(&g_pDataCtx[VencChn], &stDataParam);
            if (s32Ret != 0) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "Link list data init failed with %#x\n", s32Ret);
                return s32Ret;
            }
            rt->llist_inited = true;
        }
    }

    APP_PROF_LOG_PRINT(LEVEL_INFO, "Ven init ------------------> done \n");

    return CVI_SUCCESS;
}

int video_venc_start_locked(APP_VENC_CHN_E VencIdx)
{
    CVI_S32 s32Ret = CVI_SUCCESS;
    CVI_BOOL bSBMEnable = g_rt.snap.sys.bSBMEnable;
    APP_PARAM_VENC_CTX_S *g_pstVencCtx = &g_rt.snap.venc;
    int chn_cnt = g_pstVencCtx->s32VencChnCnt;
    if (chn_cnt < 0 || chn_cnt > VENC_CHN_MAX) return -EINVAL;

    bool seen[VENC_CHN_MAX] = {false};
    for (VENC_CHN s32ChnIdx = 0; s32ChnIdx < chn_cnt; s32ChnIdx++) {
        const APP_VENC_CHN_CFG_S *cfg = &g_pstVencCtx->astVencChnCfg[s32ChnIdx];
        if (!cfg->bEnable || !((VencIdx >> s32ChnIdx) & 0x01)) {
            continue;
        }
        VENC_CHN ch = cfg->VencChn;
        if (ch < 0 || ch >= VENC_CHN_MAX || seen[ch]) {
            return -EINVAL;
        }
        seen[ch] = true;
        int src_rc = venc_validate_vpss_source(cfg);
        if (src_rc != 0) {
            return src_rc;
        }
        const venc_chn_runtime_t *rt = &g_rt.venc[ch];
        if (!rt->created || !rt->llist_inited || rt->slot_idx != s32ChnIdx ||
            rt->recv_started || rt->thread_joinable || rt->thread_join_failed ||
            rt->llist_join_failed || atomic_load(&rt->frame_release_uncertain) ||
            atomic_load(&rt->worker_exited_early)) {
            return -EPERM;
        }
    }

    for (VENC_CHN s32ChnIdx = 0; s32ChnIdx < chn_cnt; s32ChnIdx++) {
        APP_VENC_CHN_CFG_S *pstVencChnCfg = &g_pstVencCtx->astVencChnCfg[s32ChnIdx];
        VENC_CHN VencChn = pstVencChnCfg->VencChn;
        if (!pstVencChnCfg->bEnable || !((VencIdx >> s32ChnIdx) & 0x01))
            continue;
        venc_chn_runtime_t *rt = &g_rt.venc[VencChn];

        VENC_RECV_PIC_PARAM_S stRecvParam = {0};
        stRecvParam.s32RecvPicNum = -1;

        s32Ret = CVI_VENC_StartRecvFrame(VencChn, &stRecvParam);
        if (s32Ret != CVI_SUCCESS) return s32Ret;
        rt->recv_started = true;

        if (bSBMEnable && (s32ChnIdx == 0) && (pstVencChnCfg->enBindMode != VENC_BIND_DISABLE)) {
            s32Ret = CVI_SYS_Bind(&pstVencChnCfg->astChn[0], &pstVencChnCfg->astChn[1]);
            if (s32Ret != CVI_SUCCESS) {
                APP_PROF_LOG_PRINT(LEVEL_ERROR, "CVI_SYS_Bind failed with %#x\n", s32Ret);
                return s32Ret;
            }
            rt->chn_bound = true;
        }

        atomic_store(&rt->stop_req, false);
        atomic_store(&rt->worker_exited_early, false);

        pthread_attr_t pthread_attr;
        pthread_attr_init(&pthread_attr);
        struct sched_param param;
        param.sched_priority = 80;
        pthread_attr_setschedpolicy(&pthread_attr, SCHED_RR);
        pthread_attr_setschedparam(&pthread_attr, &param);
        pthread_attr_setinheritsched(&pthread_attr, PTHREAD_EXPLICIT_SCHED);

        s32Ret = pthread_create(&rt->tid, &pthread_attr, Thread_Streaming_Proc, (CVI_VOID*)pstVencChnCfg);
        pthread_attr_destroy(&pthread_attr);
        if (s32Ret != 0) {
            APP_PROF_LOG_PRINT(LEVEL_ERROR, "[Chn %d]pthread_create failed:0x%x\n", VencChn, s32Ret);
            return -EIO;
        }
        rt->thread_joinable = true;
    }

    return CVI_SUCCESS;
}

int video_venc_teardown_locked(APP_VENC_CHN_E VencIdx)
{
    int first_err = CVI_SUCCESS;

    APP_PROF_LOG_PRINT(LEVEL_INFO, "Venc teardown VencChn=0x%x\n", VencIdx);
    for (VENC_CHN VencChn = 0; VencChn < VENC_CHN_MAX; VencChn++) {
        venc_chn_runtime_t *rt = &g_rt.venc[VencChn];
        if (!rt->thread_joinable && !rt->thread_join_failed && !rt->llist_join_failed &&
            !rt->chn_bound && !rt->recv_started && !rt->created && !rt->llist_inited) {
            continue;
        }
        if (VencIdx != APP_VENC_ALL) {
            if (rt->slot_idx < 0 || !((VencIdx >> rt->slot_idx) & 0x01)) {
                continue;
            }
        }

        if (rt->thread_joinable) {
            atomic_store(&rt->stop_req, true);
            int jrc = pthread_join(rt->tid, CVI_NULL);
            if (jrc != 0) {
                rt->thread_join_failed = true;
                rt->thread_joinable = false;
                if (first_err == CVI_SUCCESS) first_err = (jrc > 0) ? -jrc : jrc;
                continue;
            }
            APP_PROF_LOG_PRINT(LEVEL_WARN, "Venc_%d Streaming Proc done \n", VencChn);
            rt->thread_joinable = false;
            atomic_store(&rt->worker_exited_early, false);
        }
        if (rt->thread_join_failed) {
            if (first_err == CVI_SUCCESS) first_err = -EIO;
            continue;
        }
        if (rt->chn_bound) {
            CVI_S32 rc = CVI_SYS_UnBind(&rt->bind_src, &rt->bind_dst);
            if (rc != CVI_SUCCESS) { if (first_err == CVI_SUCCESS) first_err = rc; continue; }
            rt->chn_bound = false;
        }
        if (rt->recv_started) {
            CVI_S32 rc = CVI_VENC_StopRecvFrame(VencChn);
            if (rc != CVI_SUCCESS) { if (first_err == CVI_SUCCESS) first_err = rc; continue; }
            rt->recv_started = false;
        }
        if (rt->created) {
            if (atomic_load(&rt->frame_release_uncertain)) {
                if (first_err == CVI_SUCCESS) first_err = -EIO;
                continue;
            }
            CVI_S32 rc = CVI_VENC_ResetChn(VencChn);
            if (rc != CVI_SUCCESS) { if (first_err == CVI_SUCCESS) first_err = rc; continue; }
            rc = CVI_VENC_DestroyChn(VencChn);
            if (rc != CVI_SUCCESS) { if (first_err == CVI_SUCCESS) first_err = rc; continue; }
            rt->created = false;
        }
        if (!rt->created && rt->llist_inited) {
            if (rt->llist_join_failed) {
                if (first_err == CVI_SUCCESS) first_err = -EIO;
                continue;
            }
            int lrc = app_ipcam_LList_Data_DeInit(&g_pDataCtx[VencChn]);
            if (lrc != 0) {
                rt->llist_join_failed = true;
                if (first_err == CVI_SUCCESS) first_err = lrc;
                continue;
            }
            rt->llist_inited = false;
        }
        if (!rt->thread_joinable && !rt->thread_join_failed && !rt->llist_join_failed &&
            !rt->chn_bound && !rt->recv_started && !rt->created && !rt->llist_inited) {
            rt->slot_idx = -1;
        }
    }

    return first_err;
}

int app_ipcam_Venc_Init(APP_VENC_CHN_E VencIdx)
{
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VENC_INIT);
    if (auth != 0) {
        video_rt_lock_leave();
        return auth;
    }
    pthread_mutex_lock(&g_cfg_lock);
    g_rt.snap.sys = *app_ipcam_Sys_Param_Get();
    g_rt.snap.venc = *app_ipcam_Venc_Param_Get();
    pthread_mutex_unlock(&g_cfg_lock);
    int ret = video_venc_init_locked(VencIdx);
    if (ret != CVI_SUCCESS) video_venc_teardown_locked(VencIdx);
    video_legacy_finish_locked(ret);
    video_rt_lock_leave();
    return ret;
}

int app_ipcam_Venc_Start(APP_VENC_CHN_E VencIdx)
{
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VENC_START);
    if (auth != 0) {
        video_rt_lock_leave();
        return auth;
    }
    int ret = video_venc_start_locked(VencIdx);
    video_legacy_finish_locked(ret);
    video_rt_lock_leave();
    return ret;
}

int app_ipcam_Venc_Stop(APP_VENC_CHN_E VencIdx)
{
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int auth = video_legacy_authorize_locked(VIDEO_LEGACY_VENC_STOP);
    if (auth != 0) {
        video_rt_lock_leave();
        return auth;
    }
    int ret = video_venc_teardown_locked(VencIdx);
    video_legacy_finish_locked(ret);
    video_rt_lock_leave();
    return ret;
}
