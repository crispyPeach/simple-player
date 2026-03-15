#include <stdio.h>
#include <stdlib.h>

#include <SDL2/SDL.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>

#include "demux.h"
#include "decode.h"
#include "frame_queue.h"
#include "render.h"
#include "audio.h"

/* ── 视频 PTS 计时 ────────────────────────────────────────────────────────
 *
 * 以第一帧的 PTS 为基准锚点，后续每帧按相对时间计算延迟：
 *
 *   target_ms = frame->pts * av_q2d(time_base) * 1000
 *   elapsed   = SDL_GetTicks() - play_start
 *   delay     = target_ms - elapsed
 *
 * delay > 0  → SDL_Delay 等待
 * delay < 0  → 解码/渲染慢了，直接上屏（轻微掉帧）
 * delay > 1s → PTS 异常（如 seek 跳变），跳过等待
 */
static Uint32 play_start   = 0;
static int    timing_ready = 0;

static void pts_wait(double pts_sec)
{
    Uint32 pts_ms = (Uint32)(pts_sec * 1000.0);

    if (!timing_ready) {
        play_start   = SDL_GetTicks() - pts_ms;   /* 第一帧锚定 */
        timing_ready = 1;
        return;
    }

    Uint32 elapsed = SDL_GetTicks() - play_start;
    if (pts_ms > elapsed) {
        Uint32 delay = pts_ms - elapsed;
        if (delay < 1000)
            SDL_Delay(delay);
    }
}

static int render_frame(Renderer *r, AVFrame *frame, AVRational time_base)
{
    if (frame->pts != AV_NOPTS_VALUE)
        pts_wait(frame->pts * av_q2d(time_base));
    return renderer_draw(r, frame);
}

/* ────────────────────────────────────────────────────────────────────────── */

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <video_file>\n", argv[0]);
        return EXIT_FAILURE;
    }
    const char *filepath = argv[1];

    /* ── 1. 打开文件 ──────────────────────────────────────────────── */
    printf("FFmpeg  : %s\n", av_version_info());
    printf("Opening : %s\n\n", filepath);

    PlayerContext *ctx = player_open(filepath);
    if (!ctx) {
        fprintf(stderr, "Failed to open '%s'\n", filepath);
        return EXIT_FAILURE;
    }
    player_dump_info(ctx);

    /* ── 2. 视频：创建 SDL 窗口 ───────────────────────────────────── */
    if (!ctx->video_dec_ctx) {
        fprintf(stderr, "No video stream found.\n");
        player_close(ctx);
        return EXIT_FAILURE;
    }

    Renderer *r = renderer_create(
        ctx->video_dec_ctx->width,
        ctx->video_dec_ctx->height,
        filepath);
    if (!r) { player_close(ctx); return EXIT_FAILURE; }

    AVRational video_tb = ctx->fmt_ctx->streams[ctx->video_stream]->time_base;

    /* ── 3. 音频：打开 SDL 音频设备 ───────────────────────────────── */
    AudioOutput *ao = NULL;
    if (ctx->audio_dec_ctx) {
        ao = audio_output_create();
        /* 音频初始化失败不是致命错误，继续播放无声视频 */
        if (!ao)
            fprintf(stderr, "[main] audio init failed, continuing without audio\n");
    }

    /* ── 4. 帧队列 ────────────────────────────────────────────────── */
    FrameQueue video_frm_q, audio_frm_q;
    frm_queue_init(&video_frm_q);
    frm_queue_init(&audio_frm_q);

    /* ── 5. 主循环：demux → decode → render/play ─────────────────── *
     *
     * 单线程交错模式：
     *   视频包 → decode → PTS 计时 → renderer_draw → SDL 窗口
     *   音频包 → decode → swr 重采样 → SDL_QueueAudio → 声卡
     *
     * A/V 同步策略（视频时钟主导）：
     *   - 视频帧通过 pts_wait 控制显示节奏
     *   - 音频通过队列节流（MAX_QUEUE_BYTES）跟随视频节奏
     *   - 两者共用 demux 顺序，天然对齐
     */
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) goto cleanup;

    int quit   = 0;
    int vcount = 0;
    int acount = 0;

    while (!quit && av_read_frame(ctx->fmt_ctx, pkt) >= 0) {

        if (pkt->stream_index == ctx->video_stream) {
            /* ── 视频路径 ─────────────────────────────────────────── */
            decode_packet(ctx->video_dec_ctx, pkt, &video_frm_q);

            AVFrame *frame;
            while (!quit && (frame = frm_queue_get(&video_frm_q)) != NULL) {
                render_frame(r, frame, video_tb);
                av_frame_free(&frame);
                vcount++;
                quit = renderer_poll_events();
            }

        } else if (pkt->stream_index == ctx->audio_stream && ctx->audio_dec_ctx) {
            /* ── 音频路径 ─────────────────────────────────────────── */
            decode_packet(ctx->audio_dec_ctx, pkt, &audio_frm_q);

            AVFrame *frame;
            while ((frame = frm_queue_get(&audio_frm_q)) != NULL) {
                if (ao)
                    audio_output_push_frame(ao, frame);
                av_frame_free(&frame);
                acount++;
            }
        }

        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);

    /* ── 6. Flush 视频解码器（冲出 B 帧缓存）────────────────────── */
    if (!quit && ctx->video_dec_ctx) {
        decode_flush(ctx->video_dec_ctx, &video_frm_q);

        AVFrame *frame;
        while (!quit && (frame = frm_queue_get(&video_frm_q)) != NULL) {
            render_frame(r, frame, video_tb);
            av_frame_free(&frame);
            vcount++;
            quit = renderer_poll_events();
        }
    }

    printf("\n[player] video frames: %d  |  audio frames: %d\n", vcount, acount);

    /* ── 7. 等待音频播完，再等用户关闭窗口 ──────────────────────── */
    if (!quit) {
        audio_output_drain(ao);         /* 等尾音 */
        while (!renderer_poll_events()) /* 停在最后一帧，按 Q/ESC 退出 */
            SDL_Delay(50);
    }

cleanup:
    /* ── 8. 清理（注意顺序：音频先于渲染器，渲染器最后 SDL_Quit）── */
    {
        AVFrame *f;
        while ((f = frm_queue_get(&video_frm_q)) != NULL) av_frame_free(&f);
        while ((f = frm_queue_get(&audio_frm_q)) != NULL) av_frame_free(&f);
    }
    frm_queue_destroy(&video_frm_q);
    frm_queue_destroy(&audio_frm_q);
    audio_output_destroy(ao);   /* 先关闭音频设备 */
    renderer_destroy(r);        /* 再 SDL_Quit    */
    player_close(ctx);
    return EXIT_SUCCESS;
}
