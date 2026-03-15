#pragma once

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>

#include "packet_queue.h"

/* 播放器上下文：贯穿整个生命周期 */
typedef struct PlayerContext {
    AVFormatContext  *fmt_ctx;        /* 封装格式上下文       */

    int               video_stream;   /* 视频流索引，-1 表示无 */
    int               audio_stream;   /* 音频流索引，-1 表示无 */

    AVCodecContext   *video_dec_ctx;  /* 视频解码器上下文     */
    AVCodecContext   *audio_dec_ctx;  /* 音频解码器上下文     */
} PlayerContext;

/* 打开文件，分配并初始化 PlayerContext；失败返回 NULL */
PlayerContext *player_open(const char *filepath);

/* 打印媒体文件信息到 stdout */
void           player_dump_info(const PlayerContext *ctx);

/* 关闭并释放所有资源 */
void           player_close(PlayerContext *ctx);

/*
 * demux_run — 主读包循环
 *
 * 从文件读取所有 AVPacket，按流类型分发：
 *   视频包 → video_q   音频包 → audio_q   其他流丢弃
 *
 * 返回 0（正常 EOF）或负值错误码。
 * 注：调用结束后两个队列持有全部包的所有权。
 */
int demux_run(PlayerContext *ctx, PacketQueue *video_q, PacketQueue *audio_q);
