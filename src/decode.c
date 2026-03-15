#include "decode.h"

#include <stdio.h>

/*
 * 解码流程（FFmpeg 3.x+ 的 send/receive API）：
 *
 *   avcodec_send_packet(dec_ctx, pkt)
 *     → 把压缩包送进解码器（可能是 B 帧，不一定立即有输出）
 *
 *   loop: avcodec_receive_frame(dec_ctx, frame)
 *     → 取出一帧已解码的原始数据（YUV / PCM 等）
 *     → AVERROR(EAGAIN) : 解码器需要更多输入，退出循环
 *     → AVERROR_EOF     : 已冲刷完毕（仅 flush 时出现）
 *     → 其他负值        : 真正的错误
 */

int decode_packet(AVCodecContext *dec_ctx, AVPacket *pkt, FrameQueue *fq)
{
    if (!dec_ctx) return 0;     /* 该流不存在（如纯视频文件的音频） */

    /* ── 1. 送包入解码器 ────────────────────────────────────────── */
    int ret = avcodec_send_packet(dec_ctx, pkt);
    if (ret < 0) {
        /* AVERROR(EAGAIN) 不应在 send 阶段出现（除非前一轮 receive 未排空），
         * 实际项目中应重试；这里打印警告后继续尝试 receive。 */
        if (ret != AVERROR(EAGAIN)) {
            fprintf(stderr, "[decode] avcodec_send_packet error: %d\n", ret);
            return ret;
        }
    }

    /* ── 2. 循环收帧 ────────────────────────────────────────────── */
    int n = 0;
    while (1) {
        AVFrame *frame = av_frame_alloc();
        if (!frame) return -1;

        ret = avcodec_receive_frame(dec_ctx, frame);

        if (ret == 0) {
            /* 成功收到一帧，入队（转移所有权） */
            frm_queue_put(fq, frame);
            n++;
        } else {
            /* 帧没有收到，释放空帧后根据原因决定是否继续 */
            av_frame_free(&frame);

            if (ret == AVERROR(EAGAIN)) {
                /* 正常：解码器需要更多包才能输出下一帧（B 帧缓冲等） */
                break;
            } else if (ret == AVERROR_EOF) {
                /* 冲刷完毕，没有更多帧了 */
                break;
            } else {
                fprintf(stderr, "[decode] avcodec_receive_frame error: %d\n", ret);
                return ret;
            }
        }
    }

    return n;
}

int decode_flush(AVCodecContext *dec_ctx, FrameQueue *fq)
{
    return decode_packet(dec_ctx, NULL, fq);
}
