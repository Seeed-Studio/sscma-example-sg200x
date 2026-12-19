#ifndef _SOPHGO_VIDEO_INTERNAL_H_
#define _SOPHGO_VIDEO_INTERNAL_H_

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "video.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { VIDEO_STATE_EMPTY = 0, VIDEO_STATE_PARTIAL, VIDEO_STATE_RUNNING } video_lifecycle_state_t;

typedef enum {
    SYS_EMPTY = 0, SYS_DEV_NUM_SET, SYS_VB_CONFIGURED,
    SYS_VB_INITED, SYS_SYS_INITED, SYS_VIVPSS_SET, SYS_READY,
} sys_stage_t;

typedef struct {
    sys_stage_t stage;
    bool sys_init_uncertain;
    bool sys_exit_uncertain;
    bool vb_exit_uncertain;
} sys_runtime_t;

typedef enum { VI_PIPE_EMPTY = 0, VI_PIPE_CREATED, VI_PIPE_STARTED } vi_pipe_stage_t;

typedef struct {
    combo_dev_t mipi_dev;
    VI_DEV vi_dev;
    bool sns_cb_reg, dev_enabled, sns_reset_released, mclk_enabled, mipi_reset_asserted;
    bool exp_cb_inited, mipi_attr_set, sns_probed;
} vi_sns_runtime_t;

typedef struct {
    VI_PIPE vi_pipe;
    VI_CHN vi_chn;
    bool flip_cb_reg, chn_enabled;
    VI_VPSS_MODE_E mast_pipe_mode;
} vi_chn_runtime_t;

typedef struct {
    bool vi_open, vi_close_uncertain;
    uint32_t work_sns_cnt;
    vi_sns_runtime_t sns[VI_MAX_DEV_NUM];
    vi_pipe_stage_t pipe_stage[VI_MAX_DEV_NUM][WDR_MAX_PIPE_NUM];
    vi_chn_runtime_t chn[VI_MAX_DEV_NUM];
} vi_runtime_t;

typedef enum { ISP_EXIT_NONE = 0, ISP_EXIT_DONE, ISP_EXIT_UNCERTAIN } isp_exit_state_t;
typedef enum { ISP_W_IDLE = 0, ISP_W_STARTING, ISP_W_RUNNING, ISP_W_EXITED } isp_w_state_t;

typedef struct {
    VI_PIPE vi_pipe;
    bool ae_reg, awb_reg, mem_inited, isp_inited, thread_joinable, thread_join_failed, stop_req;
    isp_exit_state_t exit_state;
    isp_w_state_t w_state;
    pthread_t tid;
    pthread_mutex_t sync_lock;
    pthread_cond_t sync_cond;
} isp_runtime_t;

typedef enum {
    VPSS_GRP_EMPTY = 0, VPSS_GRP_CREATED, VPSS_GRP_CHNS_ENABLED,
    VPSS_GRP_STARTED, VPSS_GRP_BOUND, VPSS_GRP_STOPPED,
} vpss_grp_stage_t;

typedef enum {
    VPSS_CHN_EMPTY = 0, VPSS_CHN_ENABLED, VPSS_CHN_VB_ATTACHED, VPSS_CHN_SBM_UNRECLAIMED,
} vpss_chn_stage_t;

typedef struct {
    vpss_grp_stage_t stage;
    bool ever_started;
    vpss_chn_stage_t chn_stage[VPSS_MAX_PHY_CHN_NUM];
    bool buf_wrap_enabled[VPSS_MAX_PHY_CHN_NUM];
} vpss_grp_runtime_t;

typedef struct {
    bool created, llist_inited, recv_started, chn_bound, thread_joinable, thread_join_failed, llist_join_failed;
    int slot_idx;
    VPSS_GRP vpss_grp;
    MMF_CHN_S bind_src;
    MMF_CHN_S bind_dst;
    atomic_bool stop_req, worker_exited_early, frame_release_uncertain;
    pthread_t tid;
} venc_chn_runtime_t;

typedef enum {
    VIDEO_LEGACY_SYS_INIT = 0,
    VIDEO_LEGACY_SYS_DEINIT,
    VIDEO_LEGACY_VI_INIT,
    VIDEO_LEGACY_VI_DEINIT,
    VIDEO_LEGACY_VI_ISP_INIT,
    VIDEO_LEGACY_VI_ISP_START,
    VIDEO_LEGACY_VI_ISP_STOP,
    VIDEO_LEGACY_VI_ISP_DEINIT,
    VIDEO_LEGACY_VPSS_INIT,
    VIDEO_LEGACY_VPSS_DEINIT,
    VIDEO_LEGACY_VENC_INIT,
    VIDEO_LEGACY_VENC_START,
    VIDEO_LEGACY_VENC_STOP,
} video_legacy_op_t;

typedef struct {
    APP_PARAM_SYS_CFG_S sys;
    APP_PARAM_VI_CTX_S vi;
    APP_PARAM_VPSS_CFG_T vpss;
    APP_PARAM_VENC_CTX_S venc;
    bool video_mirror, video_flip;
} video_snapshot_t;

typedef struct {
    video_lifecycle_state_t state;
    bool teardown_required;
    video_snapshot_t snap;
    sys_runtime_t sys;
    vi_runtime_t vi;
    isp_runtime_t isp[VI_MAX_DEV_NUM];
    vpss_grp_runtime_t vpss[CVI_MAX_VPSS_GRP];
    venc_chn_runtime_t venc[VENC_CHN_MAX];
} video_runtime_t;

extern pthread_mutex_t g_rt_lock;
extern pthread_mutex_t g_cfg_lock;
extern __thread bool tls_in_video_cb;
extern video_runtime_t g_rt;

int video_rt_lock_enter(void);
void video_rt_lock_leave(void);

int video_param_set_venc_type_on(APP_PARAM_VENC_CTX_S *venc, int ch, PAYLOAD_TYPE_E enType, APP_RES_MODE_E res_mode);
int video_param_load_locked(void);
int video_sys_init_locked(void);
int video_sys_teardown_locked(void);
bool video_sys_is_empty(void);
int video_vi_isp_init_locked(void);
int video_vi_isp_teardown_locked(void);
int video_vi_isp_unregister_all_locked(void);
bool video_vi_isp_is_empty(void);
bool video_isp_is_empty(uint32_t idx);
int video_isp_init_locked(void);
int video_isp_start_locked(void);
int video_isp_stop_locked(void);
void video_isp_register_thermal_cb(void);
int video_vpss_init_locked(void);
int video_vpss_teardown_locked(void);
bool video_vpss_is_empty(void);
bool video_vpss_grp_is_empty(uint32_t grp);
int video_venc_init_locked(APP_VENC_CHN_E venc_idx);
int video_venc_start_locked(APP_VENC_CHN_E venc_idx);
int video_venc_teardown_locked(APP_VENC_CHN_E venc_idx);
bool video_venc_is_empty(void);
bool video_venc_blocks_vpss_grp(VPSS_GRP grp);
bool video_venc_any_worker_exited_early(void);
void video_cb_invoke(VENC_CHN ch, void *pData, void *pCtx);
void video_state_refresh_locked(void);
void video_legacy_finish_locked(int rc);
int video_legacy_authorize_locked(video_legacy_op_t op);

#ifdef __cplusplus
}
#endif

#endif /* _SOPHGO_VIDEO_INTERNAL_H_ */
