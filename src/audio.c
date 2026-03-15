#include "audio.h"

#include <SDL2/SDL.h>
#include <libswresample/swresample.h>
#include <libavutil/samplefmt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── 输出格式常量 ─────────────────────────────────────────────────────────── */
#define OUT_SAMPLE_RATE   44100
#define OUT_CHANNELS      2
#define OUT_SAMPLE_FMT    AV_SAMPLE_FMT_S16  /* SDL AUDIO_S16SYS 对应格式 */

/*
 * SDL 音频队列节流上限 = 200ms
 *
 * 防止音频预读太多导致 A/V 不同步：
 *   200ms × 44100 × 2ch × 2bytes = 35280 bytes
 */
#define MAX_QUEUE_MS      200
#define MAX_QUEUE_BYTES   \
    (OUT_SAMPLE_RATE * OUT_CHANNELS * (int)sizeof(int16_t) * MAX_QUEUE_MS / 1000)

/* ── 结构体（仅此文件可见）──────────────────────────────────────────────── */
struct AudioOutput {
    SDL_AudioDeviceID   dev_id;

    struct SwrContext  *swr_ctx;

    /* 记录上次初始化时的输入参数，用来检测是否需要重建 SwrContext */
    int                 in_sample_rate;
    enum AVSampleFormat in_fmt;
    AVChannelLayout     in_ch_layout;   /* 需要用 av_channel_layout_copy/uninit 管理 */
};

/* ── 创建 / 销毁 ─────────────────────────────────────────────────────────── */

AudioOutput *audio_output_create(void)
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        fprintf(stderr, "[audio] SDL_InitSubSystem: %s\n", SDL_GetError());
        return NULL;
    }

    AudioOutput *ao = calloc(1, sizeof(*ao));
    if (!ao) return NULL;

    /*
     * SDL_OpenAudioDevice 参数说明：
     *   device  = NULL  → 使用默认输出设备
     *   iscapture = 0   → 播放模式
     *   callback = NULL → 使用 SDL_QueueAudio 推送模式（无回调）
     *   allowed_changes = 0 → 强制使用 desired 中的格式，不允许 SDL 修改
     */
    SDL_AudioSpec desired = {
        .freq     = OUT_SAMPLE_RATE,
        .format   = AUDIO_S16SYS,
        .channels = OUT_CHANNELS,
        .silence  = 0,
        .samples  = 1024,    /* 内部缓冲块大小（推送模式下是建议值） */
        .callback = NULL,
        .userdata = NULL,
    };
    SDL_AudioSpec obtained;

    ao->dev_id = SDL_OpenAudioDevice(NULL, 0, &desired, &obtained, 0);
    if (ao->dev_id == 0) {
        fprintf(stderr, "[audio] SDL_OpenAudioDevice: %s\n", SDL_GetError());
        free(ao);
        return NULL;
    }

    /* SDL 音频设备默认暂停，需要手动启动 */
    SDL_PauseAudioDevice(ao->dev_id, 0);

    printf("[audio] device opened: %d Hz  %d ch  S16\n",
           obtained.freq, obtained.channels);
    return ao;
}

void audio_output_destroy(AudioOutput *ao)
{
    if (!ao) return;
    SDL_CloseAudioDevice(ao->dev_id);
    swr_free(&ao->swr_ctx);
    av_channel_layout_uninit(&ao->in_ch_layout);
    free(ao);
}

/* ── 懒初始化 / 重建 SwrContext ──────────────────────────────────────────── */

/*
 * 当输入格式（采样率 / 声道布局 / 样本格式）第一次出现或发生变化时，
 * 销毁旧的 swr_ctx 并重新初始化。
 *
 * 使用 swr_alloc_set_opts2（FFmpeg 5.1+ API），支持 AVChannelLayout。
 */
static int ensure_swr(AudioOutput *ao, const AVFrame *frame)
{
    /* 比较新旧输入参数，完全一致则复用 */
    if (ao->swr_ctx &&
        ao->in_sample_rate == frame->sample_rate &&
        ao->in_fmt         == (enum AVSampleFormat)frame->format &&
        av_channel_layout_compare(&ao->in_ch_layout, &frame->ch_layout) == 0)
        return 0;

    /* 参数变了，释放旧上下文 */
    swr_free(&ao->swr_ctx);
    av_channel_layout_uninit(&ao->in_ch_layout);

    /* 保存新输入参数 */
    ao->in_sample_rate = frame->sample_rate;
    ao->in_fmt         = (enum AVSampleFormat)frame->format;
    av_channel_layout_copy(&ao->in_ch_layout, &frame->ch_layout);

    /*
     * 构建重采样上下文：
     *   输入：frame 的声道布局、样本格式、采样率
     *   输出：Stereo S16 44100Hz
     */
    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    int ret = swr_alloc_set_opts2(
        &ao->swr_ctx,
        &out_layout,   OUT_SAMPLE_FMT, OUT_SAMPLE_RATE,   /* 输出 */
        &frame->ch_layout, (enum AVSampleFormat)frame->format, frame->sample_rate, /* 输入 */
        0, NULL);
    if (ret < 0) {
        fprintf(stderr, "[audio] swr_alloc_set_opts2 error: %d\n", ret);
        return ret;
    }

    ret = swr_init(ao->swr_ctx);
    if (ret < 0) {
        fprintf(stderr, "[audio] swr_init error: %d\n", ret);
        swr_free(&ao->swr_ctx);
        return ret;
    }

    char layout_name[64] = {0};
    av_channel_layout_describe(&frame->ch_layout, layout_name, sizeof(layout_name));
    printf("[audio] swr: %s %s %dHz  →  stereo s16 %dHz\n",
           layout_name,
           av_get_sample_fmt_name((enum AVSampleFormat)frame->format),
           frame->sample_rate,
           OUT_SAMPLE_RATE);
    return 0;
}

/* ── 推送一帧音频 ────────────────────────────────────────────────────────── */

int audio_output_push_frame(AudioOutput *ao, AVFrame *frame)
{
    /* ── 1. 保证重采样上下文与当前帧格式匹配 ───────────────────────── */
    if (ensure_swr(ao, frame) < 0)
        return -1;

    /*
     * ── 2. 计算输出采样数 ─────────────────────────────────────────────
     *
     * swr_get_delay：重采样器内部还缓存了多少"未输出"的输入采样
     *   （因为输入/输出采样率不整除时会产生余数）
     * av_rescale_rnd：把 (缓存采样 + 本帧采样) 按比例换算到输出采样率，
     *   向上取整，保证输出缓冲不会溢出。
     */
    int64_t delay      = swr_get_delay(ao->swr_ctx, frame->sample_rate);
    int     out_count  = (int)av_rescale_rnd(
        delay + frame->nb_samples,
        OUT_SAMPLE_RATE, frame->sample_rate, AV_ROUND_UP);

    /*
     * ── 3. 分配输出缓冲（S16 Interleaved Stereo）─────────────────────
     *
     * AV_SAMPLE_FMT_S16 是 packed（交错）格式：
     *   L0 R0 L1 R1 L2 R2 ...
     * av_samples_alloc 分配的是一整块连续内存，out_buf[0] 指向起始地址。
     */
    uint8_t *out_buf      = NULL;
    int      out_linesize = 0;
    if (av_samples_alloc(&out_buf, &out_linesize,
                         OUT_CHANNELS, out_count,
                         OUT_SAMPLE_FMT, 0) < 0) {
        fprintf(stderr, "[audio] av_samples_alloc failed\n");
        return -1;
    }

    /*
     * ── 4. 重采样 ─────────────────────────────────────────────────────
     *
     * swr_convert 返回实际写入输出缓冲的采样数（可能 < out_count）。
     * 输入传 frame->data（可能是 planar 格式，swr 内部处理交错转换）。
     */
    int got = swr_convert(ao->swr_ctx,
                          &out_buf, out_count,
                          (const uint8_t **)frame->data, frame->nb_samples);
    if (got < 0) {
        fprintf(stderr, "[audio] swr_convert error: %d\n", got);
        av_freep(&out_buf);
        return got;
    }

    /*
     * ── 5. 节流：如果 SDL 队列积累太多，等待消化 ──────────────────────
     *
     * 防止音频跑太快超过视频 PTS，导致 A/V 不同步。
     * 200ms 上限在单线程模式下已足够。
     */
    while (SDL_GetQueuedAudioSize(ao->dev_id) > (Uint32)MAX_QUEUE_BYTES)
        SDL_Delay(5);

    /*
     * ── 6. 推入 SDL 音频队列 ──────────────────────────────────────────
     *
     * SDL_QueueAudio 把数据追加到声卡驱动的内部环形缓冲区，
     * 声卡以 OUT_SAMPLE_RATE 的速率从中取出并播放，无需我们额外处理。
     */
    int byte_count = got * OUT_CHANNELS * (int)sizeof(int16_t);
    if (SDL_QueueAudio(ao->dev_id, out_buf, (Uint32)byte_count) < 0)
        fprintf(stderr, "[audio] SDL_QueueAudio: %s\n", SDL_GetError());

    av_freep(&out_buf);
    return got;
}

/* ── 等待尾音播完 ─────────────────────────────────────────────────────────── */

void audio_output_drain(AudioOutput *ao)
{
    if (!ao) return;
    /* SDL 队列清空说明硬件已播完最后一个样本 */
    while (SDL_GetQueuedAudioSize(ao->dev_id) > 0)
        SDL_Delay(10);
}
