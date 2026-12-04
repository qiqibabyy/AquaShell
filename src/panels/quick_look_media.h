#ifndef AQUASHELL_QUICK_LOOK_MEDIA_H
#define AQUASHELL_QUICK_LOOK_MEDIA_H

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AsQlMediaPlayer AsQlMediaPlayer;

typedef struct AsQlMediaState {
    BOOL ready;
    BOOL failed;
    BOOL has_video;
    BOOL has_audio;
    BOOL playing;
    BOOL ended;
    BOOL muted;
    UINT video_width;
    UINT video_height;
    UINT sample_rate;
    UINT channels;
    uint64_t duration_ms;
    uint64_t position_ms;
    uint64_t frame_seq;
    float levels[12];
} AsQlMediaState;

/* 创建并异步初始化媒体播放器；每当就绪、视频帧更新或状态变化时向 notify_hwnd 投递 notify_msg */
AsQlMediaPlayer *as_ql_media_create(const wchar_t *path, HWND notify_hwnd, UINT notify_msg, BOOL autoplay);
void as_ql_media_destroy(AsQlMediaPlayer *player);

void as_ql_media_toggle_play(AsQlMediaPlayer *player);
void as_ql_media_set_playing(AsQlMediaPlayer *player, BOOL playing);
void as_ql_media_seek(AsQlMediaPlayer *player, uint64_t position_ms);
void as_ql_media_set_muted(AsQlMediaPlayer *player, BOOL muted);

void as_ql_media_get_state(AsQlMediaPlayer *player, AsQlMediaState *out);
/* 若有更新帧（frame_seq 变化），将 PBGRA 视频帧拷贝到 *io_buf 并返回 TRUE */
BOOL as_ql_media_copy_frame(AsQlMediaPlayer *player, BYTE **io_buf, size_t *io_cap,
    UINT *out_w, UINT *out_h, UINT *out_stride, uint64_t *io_frame_seq);

#ifdef __cplusplus
}
#endif

#endif
