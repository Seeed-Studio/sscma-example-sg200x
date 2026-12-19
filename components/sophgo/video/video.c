#include <string.h>
#include "src/video_internal.h"

pthread_mutex_t g_rt_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
__thread bool tls_in_video_cb = false;
static __thread volatile sig_atomic_t tls_rt_lock_busy = 0;
video_runtime_t g_rt = { 0 };

int video_rt_lock_enter(void) {
    if (tls_in_video_cb || tls_rt_lock_busy != 0) {
        return -EDEADLK;
    }
    tls_rt_lock_busy = 1;
    atomic_signal_fence(memory_order_acq_rel);
    int rc = pthread_mutex_lock(&g_rt_lock);
    if (rc != 0) {
        atomic_signal_fence(memory_order_acq_rel);
        tls_rt_lock_busy = 0;
        return (rc > 0) ? -rc : rc;
    }
    return 0;
}

void video_rt_lock_leave(void) {
    pthread_mutex_unlock(&g_rt_lock);
    atomic_signal_fence(memory_order_acq_rel);
    tls_rt_lock_busy = 0;
}

static bool video_mirror = false;
static bool video_flip   = false;

/* VPSS output blocks for channels that feed the encoder. VENC keeps 3 input
 * frames in flight, so with the default 4 VPSS had one free block and the ISP
 * trigger for 2 of every 3 sensor frames was refused ("No sc-2 buffer
 * available"): every stream ran at 10 fps whatever it was configured to.
 * 6 leaves VPSS a spare block at 30 fps (measured MinFree 1). A caller's
 * blkcnt wins, e.g. to keep large-resolution pools within the ION budget. */
#define VENC_CHN_VB_BLK_NUM 6

static bool isEncoded(const video_ch_param_t* param) {
    return param != NULL && (param->format == VIDEO_FORMAT_H264 || param->format == VIDEO_FORMAT_H265);
}

/* Rate VPSS receives from the ISP: the sensor rate when the VI channel sets
 * one, else the 30 fps the shipped sensor configs run at (sensors.c). */
static int sensorFpsOn(const APP_PARAM_VI_CTX_S* vi) {
    if (vi != NULL && vi->astChnInfo[0].f32Fps > 0) {
        return (int)vi->astChnInfo[0].f32Fps;
    }
    return 30;
}

static bool isViVpssOnlineOn(const APP_PARAM_SYS_CFG_S* sys_cfg) {
    return sys_cfg != NULL && sys_cfg->stVIVPSSMode.aenMode[0] == VI_OFFLINE_VPSS_ONLINE;
}

static int setVbPoolOn(APP_PARAM_SYS_CFG_S* sys, video_ch_index_t ch, const video_ch_param_t* param) {

    if (ch >= sys->vb_pool_num) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "ch(%d) > vb_pool_num(%d)\n", ch, sys->vb_pool_num);
        return -1;
    }
    if (param == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "param is null\n");
        return -1;
    }

    APP_PARAM_VB_CFG_S* vb = &sys->vb_pool[ch];
    vb->bEnable            = 1;
    vb->width              = param->width;
    vb->height             = param->height;
    vb->fmt                = (param->format == VIDEO_FORMAT_RGB888) ? PIXEL_FORMAT_RGB_888 : PIXEL_FORMAT_NV21;
    if (param->blkcnt > 0) {
        vb->vb_blk_num = param->blkcnt;
    } else if (isEncoded(param)) {
        vb->vb_blk_num = VENC_CHN_VB_BLK_NUM;
    }

    return 0;
}

static int setGrpChnOn(const APP_PARAM_SYS_CFG_S* sys, const APP_PARAM_VI_CTX_S* vi,
                       APP_PARAM_VPSS_CFG_T* vpss, int grp, video_ch_index_t ch,
                       const video_ch_param_t* param) {

    /* VPSS channel output width limits in VI-VPSS online mode (per-channel
     * scaler assignment: sc_d/sc_v1/sc_v2). Exceeding the limit makes the
     * kernel hand the hardware an impossible job that silently never
     * completes (the tile fallback is disabled for online input), so reject
     * it here where it is observable. */
    static const uint32_t chn_max_w[VIDEO_CH_MAX] = {1920, 2880, 1920};
    if (param->width > chn_max_w[ch]) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "chn(%d) width(%d) exceeds scaler limit(%d)\n", ch, param->width, chn_max_w[ch]);
        return -1;
    }

    if (grp < 0 || (CVI_U32)grp >= vpss->u32GrpCnt) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "grp(%d) > u32GrpCnt(%d)\n", grp, vpss->u32GrpCnt);
        return -1;
    }
    if (ch >= VIDEO_CH_MAX) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "ch(%d) > VIDEO_CH_MAX(%d)\n", ch, VIDEO_CH_MAX);
        return -1;
    }
    if (param == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "param is null\n");
        return -1;
    }

    APP_VPSS_GRP_CFG_T* pgrp  = &vpss->astVpssGrpCfg[grp];
    pgrp->abChnEnable[ch]     = 1;
    pgrp->aAttachEn[ch]       = 1;
    VPSS_CHN_ATTR_S* vpss_chn = &pgrp->astVpssChnAttr[ch];
    vpss_chn->u32Width        = param->width;
    vpss_chn->u32Height       = param->height;
    vpss_chn->enPixelFormat   = (param->format == VIDEO_FORMAT_RGB888) ? PIXEL_FORMAT_RGB_888 : PIXEL_FORMAT_NV21;
    /* Drop frames in hardware down to the configured rate — but only when the
     * VPSS group runs offline. In VI-VPSS online mode (VI_OFFLINE_VPSS_ONLINE,
     * the shipped default on SG2002) the group is synchronous with the ISP, so
     * gating any channel throttles the whole group down to the slowest gated
     * dst rate: gating the JPEG preview channel (15 fps) dragged the un-gated
     * H264 RTSP stream from ~28 fps down to ~15 fps. Runtime decreases (Camera
     * kFps) and unbound pump channels go through the software gate. */
    vpss_chn->stFrameRate.s32SrcFrameRate = -1;
    vpss_chn->stFrameRate.s32DstFrameRate = -1;
    if (!isViVpssOnlineOn(sys) && param->fps > 0 && param->fps < sensorFpsOn(vi)) {
        vpss_chn->stFrameRate.s32SrcFrameRate = sensorFpsOn(vi);
        vpss_chn->stFrameRate.s32DstFrameRate = param->fps;
    }

    return 0;
}

static int setVencChnOn(const APP_PARAM_SYS_CFG_S* sys, const APP_PARAM_VI_CTX_S* vi,
                        APP_PARAM_VENC_CTX_S* venc, video_ch_index_t ch,
                        const video_ch_param_t* param, APP_RES_MODE_E res_mode) {

    if ((CVI_S32)ch >= venc->s32VencChnCnt) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "ch(%d) > u32ChnCnt(%d)\n", ch, venc->s32VencChnCnt);
        return -1;
    }

    if (param == NULL) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "param is null\n");
        return -1;
    }

    PAYLOAD_TYPE_E enType = PT_JPEG;
    if (VIDEO_FORMAT_H264 == param->format) {
        enType = PT_H264;
    } else if (VIDEO_FORMAT_H265 == param->format) {
        enType = PT_H265;
    }
    video_param_set_venc_type_on(venc, ch, enType, res_mode);
    APP_VENC_CHN_CFG_S* pvchn = &venc->astVencChnCfg[ch];
    pvchn->bEnable            = 1;
    pvchn->u32Width           = param->width;
    pvchn->u32Height          = param->height;
    pvchn->u32DstFrameRate    = param->fps;
    if (isEncoded(param) && param->fps > 0) {
        pvchn->u32SrcFrameRate = isViVpssOnlineOn(sys) ? sensorFpsOn(vi) : param->fps;
    }

    if ((VIDEO_FORMAT_RGB888 == param->format) || (VIDEO_FORMAT_NV21 == param->format)) {
        pvchn->no_need_venc = 1;
    }

    return 0;
}

static bool video_sys_is_ready(void) {
    return g_rt.sys.stage == SYS_READY &&
           !g_rt.sys.sys_init_uncertain &&
           !g_rt.sys.sys_exit_uncertain &&
           !g_rt.sys.vb_exit_uncertain;
}

static bool video_vi_is_ready(void) {
    if (!g_rt.vi.vi_open || g_rt.vi.vi_close_uncertain ||
        g_rt.vi.work_sns_cnt == 0 || g_rt.vi.work_sns_cnt > VI_MAX_DEV_NUM) {
        return false;
    }
    for (uint32_t i = 0; i < g_rt.vi.work_sns_cnt; i++) {
        const vi_sns_runtime_t *sns = &g_rt.vi.sns[i];
        if (!sns->sns_cb_reg || !sns->dev_enabled ||
            g_rt.vi.pipe_stage[i][0] != VI_PIPE_STARTED) {
            return false;
        }
    }
    return true;
}

static bool video_all_isp_is_empty(void) {
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (!video_isp_is_empty(i)) {
            return false;
        }
    }
    return true;
}

static bool video_isp_is_ready_to_start(void) {
    if (g_rt.vi.work_sns_cnt == 0 || g_rt.vi.work_sns_cnt > VI_MAX_DEV_NUM) {
        return false;
    }
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (g_rt.isp[i].exit_state == ISP_EXIT_UNCERTAIN || g_rt.isp[i].thread_join_failed) {
            return false;
        }
    }
    for (uint32_t i = 0; i < g_rt.vi.work_sns_cnt; i++) {
        const isp_runtime_t *rt = &g_rt.isp[i];
        if (!rt->isp_inited || rt->thread_joinable || rt->thread_join_failed || rt->exit_state != ISP_EXIT_NONE) {
            return false;
        }
    }
    return true;
}

static bool video_isp_is_ready(void) {
    if (g_rt.vi.work_sns_cnt == 0 || g_rt.vi.work_sns_cnt > VI_MAX_DEV_NUM) {
        return false;
    }
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (g_rt.isp[i].exit_state == ISP_EXIT_UNCERTAIN || g_rt.isp[i].thread_join_failed) {
            return false;
        }
    }
    for (uint32_t i = 0; i < g_rt.vi.work_sns_cnt; i++) {
        const isp_runtime_t *rt = &g_rt.isp[i];
        if (!rt->isp_inited || rt->thread_join_failed || rt->exit_state != ISP_EXIT_NONE) {
            return false;
        }
    }
    return true;
}

static bool video_vpss_is_ready(void) {
    bool has_active = false;
    for (uint32_t g = 0; g < CVI_MAX_VPSS_GRP; g++) {
        const vpss_grp_runtime_t *rt = &g_rt.vpss[g];
        for (VPSS_CHN c = 0; c < VPSS_MAX_PHY_CHN_NUM; c++) {
            if (rt->chn_stage[c] == VPSS_CHN_SBM_UNRECLAIMED) {
                return false;
            }
        }
        if (rt->stage == VPSS_GRP_STARTED || rt->stage == VPSS_GRP_BOUND) {
            has_active = true;
        } else if (rt->stage != VPSS_GRP_EMPTY) {
            return false;
        }
    }
    return has_active;
}

int video_legacy_authorize_locked(video_legacy_op_t op) {
    if (g_rt.state == VIDEO_STATE_RUNNING) {
        return -EPERM;
    }
    switch (op) {
        case VIDEO_LEGACY_SYS_DEINIT:
        case VIDEO_LEGACY_VPSS_DEINIT:
        case VIDEO_LEGACY_VENC_STOP:
            g_rt.teardown_required = true;
            return 0;
        case VIDEO_LEGACY_VI_DEINIT:
        case VIDEO_LEGACY_VI_ISP_STOP:
        case VIDEO_LEGACY_VI_ISP_DEINIT:
            if (!video_vpss_is_empty()) {
                return -EPERM;
            }
            g_rt.teardown_required = true;
            return 0;
        default:
            break;
    }
    if (g_rt.teardown_required) {
        return -EPERM;
    }
    switch (op) {
        case VIDEO_LEGACY_SYS_INIT:
            return (g_rt.state == VIDEO_STATE_EMPTY) ? 0 : -EPERM;
        case VIDEO_LEGACY_VI_INIT:
            return (video_sys_is_ready() && video_vi_isp_is_empty()) ? 0 : -EPERM;
        case VIDEO_LEGACY_VI_ISP_INIT:
            return (video_sys_is_ready() && video_vi_is_ready() && video_all_isp_is_empty()) ? 0 : -EPERM;
        case VIDEO_LEGACY_VI_ISP_START:
            return (video_sys_is_ready() && video_vi_is_ready() && video_isp_is_ready_to_start()) ? 0 : -EPERM;
        case VIDEO_LEGACY_VPSS_INIT:
            return (video_sys_is_ready() && video_vi_is_ready() && video_isp_is_ready() && video_vpss_is_empty()) ? 0 : -EPERM;
        case VIDEO_LEGACY_VENC_INIT:
            return (video_sys_is_ready() && video_vi_is_ready() && video_isp_is_ready() && video_vpss_is_ready() && video_venc_is_empty()) ? 0 : -EPERM;
        case VIDEO_LEGACY_VENC_START:
            return (video_sys_is_ready() && video_vi_is_ready() && video_isp_is_ready() && video_vpss_is_ready()) ? 0 : -EPERM;
        default:
            return -EPERM;
    }
}

void video_state_refresh_locked(void) {
    if (video_sys_is_empty() && video_vi_isp_is_empty() &&
        video_vpss_is_empty() && video_venc_is_empty()) {
        g_rt.state = VIDEO_STATE_EMPTY;
        g_rt.teardown_required = false;
    } else if (g_rt.state != VIDEO_STATE_RUNNING) {
        g_rt.state = VIDEO_STATE_PARTIAL;
    }
}

void video_legacy_finish_locked(int rc) {
    if (rc != 0) {
        g_rt.teardown_required = true;
    }
    video_state_refresh_locked();
}

static int deinitVideo_locked(void) {
    int first = 0;
    int rc = video_venc_teardown_locked(APP_VENC_ALL);
    if (rc != CVI_SUCCESS && !first) first = rc;
    rc = video_vpss_teardown_locked();
    if (rc != CVI_SUCCESS && !first) first = rc;
    rc = video_vi_isp_teardown_locked();
    if (rc != CVI_SUCCESS && !first) first = rc;
    rc = video_sys_teardown_locked();
    if (rc != CVI_SUCCESS && !first) first = rc;
    if (video_sys_is_empty() && video_vi_isp_is_empty() &&
        video_vpss_is_empty() && video_venc_is_empty()) {
        g_rt.state = VIDEO_STATE_EMPTY;
        g_rt.teardown_required = false;
    } else {
        g_rt.state = VIDEO_STATE_PARTIAL;
        g_rt.teardown_required = true;
        if (!first) first = -EIO;
    }
    return first;
}

static bool video_has_unrecoverable_state_locked(void) {
    if (g_rt.sys.sys_init_uncertain || g_rt.sys.sys_exit_uncertain ||
        g_rt.sys.vb_exit_uncertain || g_rt.vi.vi_close_uncertain) {
        return true;
    }
    for (uint32_t i = 0; i < VI_MAX_DEV_NUM; i++) {
        if (g_rt.isp[i].exit_state == ISP_EXIT_UNCERTAIN ||
            g_rt.isp[i].thread_join_failed) {
            return true;
        }
    }
    for (uint32_t g = 0; g < CVI_MAX_VPSS_GRP; g++) {
        for (VPSS_CHN c = 0; c < VPSS_MAX_PHY_CHN_NUM; c++) {
            if (g_rt.vpss[g].chn_stage[c] == VPSS_CHN_SBM_UNRECLAIMED) {
                return true;
            }
        }
    }
    for (int ch = 0; ch < VENC_CHN_MAX; ch++) {
        if (g_rt.venc[ch].thread_join_failed ||
            g_rt.venc[ch].llist_join_failed ||
            atomic_load(&g_rt.venc[ch].frame_release_uncertain)) {
            return true;
        }
    }
    return false;
}

static int video_reclaim_partial_locked(void) {
    if (g_rt.state != VIDEO_STATE_PARTIAL) {
        return 0;
    }
    if (!g_rt.teardown_required) {
        return -EBUSY;
    }
    if (video_has_unrecoverable_state_locked()) {
        return -EIO;
    }
    deinitVideo_locked();
    if (g_rt.state == VIDEO_STATE_EMPTY && !g_rt.teardown_required) {
        return 0;
    }
    return video_has_unrecoverable_state_locked() ? -EIO : -EBUSY;
}

int initVideo(void) {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int rrc = video_reclaim_partial_locked();
    if (rrc != 0) {
        video_rt_lock_leave();
        return rrc;
    }
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return -EBUSY;
    }
    int rc = video_param_load_locked();
    if (rc == 0) {
        pthread_mutex_lock(&g_cfg_lock);
        video_mirror = false;
        video_flip   = false;
        pthread_mutex_unlock(&g_cfg_lock);
    }
    video_rt_lock_leave();
    return rc;
}

int deinitVideo(void) {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    if (g_rt.state == VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return 0;
    }
    int rc = deinitVideo_locked();
    video_rt_lock_leave();
    return rc;
}

int startVideo() {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    if (g_rt.state == VIDEO_STATE_RUNNING) {
        int rc = video_venc_any_worker_exited_early() ? -EIO : 0;
        video_rt_lock_leave();
        return rc;
    }
    int rrc = video_reclaim_partial_locked();
    if (rrc != 0) {
        video_rt_lock_leave();
        return rrc;
    }
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return -EBUSY;
    }
    pthread_mutex_lock(&g_cfg_lock);
    g_rt.snap.sys          = *app_ipcam_Sys_Param_Get();
    g_rt.snap.vi           = *app_ipcam_Vi_Param_Get();
    g_rt.snap.vpss         = *app_ipcam_Vpss_Param_Get();
    g_rt.snap.venc         = *app_ipcam_Venc_Param_Get();
    g_rt.snap.video_mirror = video_mirror;
    g_rt.snap.video_flip   = video_flip;
    pthread_mutex_unlock(&g_cfg_lock);

    int ret = video_sys_init_locked();
    if (ret == 0) ret = video_vi_isp_init_locked();
    if (ret == 0) ret = video_vpss_init_locked();
    if (ret == 0) ret = video_venc_init_locked(APP_VENC_ALL);
    if (ret == 0) ret = video_venc_start_locked(APP_VENC_ALL);
    if (ret != 0) {
        deinitVideo_locked();
        video_rt_lock_leave();
        return ret;
    }
    g_rt.state = VIDEO_STATE_RUNNING;
    video_rt_lock_leave();
    return 0;
}

int setupVideo(video_ch_index_t ch, const video_ch_param_t* param) {
    if (tls_in_video_cb) return -EDEADLK;
    if (ch >= VIDEO_CH_MAX || param == NULL || param->format >= VIDEO_FORMAT_COUNT) {
        APP_PROF_LOG_PRINT(LEVEL_ERROR, "invalid setupVideo args ch(%d)\n", ch);
        return -EINVAL;
    }
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int rrc = video_reclaim_partial_locked();
    if (rrc != 0) {
        video_rt_lock_leave();
        return rrc;
    }
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return -EBUSY;
    }
    APP_RES_MODE_E res_mode = app_ipcam_Param_GetResMode();
    pthread_mutex_lock(&g_cfg_lock);
    APP_PARAM_SYS_CFG_S st_sys   = *app_ipcam_Sys_Param_Get();
    APP_PARAM_VPSS_CFG_T st_vpss = *app_ipcam_Vpss_Param_Get();
    APP_PARAM_VENC_CTX_S st_venc = *app_ipcam_Venc_Param_Get();
    const APP_PARAM_VI_CTX_S* vi = app_ipcam_Vi_Param_Get();

    int rc = setVbPoolOn(&st_sys, ch, param);
    if (rc == 0) rc = setGrpChnOn(&st_sys, vi, &st_vpss, 0, ch, param);
    if (rc == 0) rc = setVencChnOn(&st_sys, vi, &st_venc, ch, param, res_mode);
    if (rc == 0) {
        *app_ipcam_Sys_Param_Get()  = st_sys;
        *app_ipcam_Vpss_Param_Get() = st_vpss;
        *app_ipcam_Venc_Param_Get() = st_venc;
    } else {
        rc = -EINVAL;
    }
    pthread_mutex_unlock(&g_cfg_lock);
    video_rt_lock_leave();
    return rc;
}

int registerVideoFrameHandler(video_ch_index_t ch, int index, pfpDataConsumes handler, void* pUserData) {
    if (ch >= VIDEO_CH_MAX) {
        return -EINVAL;
    }
    return app_ipcam_Venc_Consumes_Set(ch, index, handler, pUserData);
}

int getVideoSnsMaxRes(uint32_t* w, uint32_t* h, uint8_t* fps) {
    uint16_t w16 = 0, h16 = 0;

    if (app_ipcam_Get_SnsMaxRes(&w16, &h16, fps) != 0) {
        return -1;
    }
    if (w) *w = w16;
    if (h) *h = h16;
    return 0;
}

int setVideoMirror(bool mirror) {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int rrc = video_reclaim_partial_locked();
    if (rrc != 0) {
        video_rt_lock_leave();
        return rrc;
    }
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return -EBUSY;
    }
    pthread_mutex_lock(&g_cfg_lock);
    video_mirror = mirror;
    pthread_mutex_unlock(&g_cfg_lock);
    video_rt_lock_leave();
    return 0;
}
int setVideoFlip(bool flip) {
    int lrc = video_rt_lock_enter();
    if (lrc != 0) return lrc;
    int rrc = video_reclaim_partial_locked();
    if (rrc != 0) {
        video_rt_lock_leave();
        return rrc;
    }
    if (g_rt.state != VIDEO_STATE_EMPTY) {
        video_rt_lock_leave();
        return -EBUSY;
    }
    pthread_mutex_lock(&g_cfg_lock);
    video_flip = flip;
    pthread_mutex_unlock(&g_cfg_lock);
    video_rt_lock_leave();
    return 0;
}
int getVideoMirror() {
    pthread_mutex_lock(&g_cfg_lock);
    int v = video_mirror ? 1 : 0;
    pthread_mutex_unlock(&g_cfg_lock);
    return v;
}
int getVideoFlip() {
    pthread_mutex_lock(&g_cfg_lock);
    int v = video_flip ? 1 : 0;
    pthread_mutex_unlock(&g_cfg_lock);
    return v;
}
