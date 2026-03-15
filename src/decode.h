#pragma once

#include <libavcodec/avcodec.h>

#include "frame_queue.h"

/*
 * decode_packet — 送一个包进解码器，把所有能收到的帧推入 fq。
 *
 *   dec_ctx : 已打开的解码器上下文
 *   pkt     : 待解码的包（所有权不转移，函数内不会 free）
 *             传 NULL 表示发送 EOF，冲刷解码器缓存
 *   fq      : 输出帧队列（接管收到的 AVFrame* 所有权）
 *
 * 返回本次收到的帧数（>=0），或负值错误码。
 */
int decode_packet(AVCodecContext *dec_ctx, AVPacket *pkt, FrameQueue *fq);

/*
 * decode_flush — 发送 EOF 包，冲刷解码器内部缓存帧到 fq。
 * 等同于 decode_packet(dec_ctx, NULL, fq)，单独封装以提高可读性。
 */
int decode_flush(AVCodecContext *dec_ctx, FrameQueue *fq);
