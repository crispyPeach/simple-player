#include "demux.h"

#include <stdio.h>
#include <stdlib.h>

#include <libavutil/log.h>

/* ── 内部辅助：打开并初始化一个解码器上下文 ──────────────────────────────── */
static AVCodecContext *open_codec(AVFormatContext *fmt_ctx, int stream_index)
{
    if (stream_index < 0)
        return NULL;

    AVStream          *stream = fmt_ctx->streams[stream_index];
    const AVCodec     *codec  = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        fprintf(stderr, "No decoder found for stream %d\n", stream_index);
        return NULL;
    }

    AVCodecContext *dec_ctx = avcodec_alloc_context3(codec);
    if (!dec_ctx) {
        fprintf(stderr, "avcodec_alloc_context3 failed\n");
        return NULL;
    }

    if (avcodec_parameters_to_context(dec_ctx, stream->codecpar) < 0) {
        fprintf(stderr, "avcodec_parameters_to_context failed\n");
        avcodec_free_context(&dec_ctx);
        return NULL;
    }

    if (avcodec_open2(dec_ctx, codec, NULL) < 0) {
        fprintf(stderr, "avcodec_open2 failed\n");
        avcodec_free_context(&dec_ctx);
        return NULL;
    }

    return dec_ctx;
}

/* ── 找到最佳流索引（有则返回，无则返回 -1，不报错） ─────────────────────── */
static int find_best_stream(AVFormatContext *fmt_ctx, enum AVMediaType type)
{
    int idx = av_find_best_stream(fmt_ctx, type, -1, -1, NULL, 0);
    return (idx >= 0) ? idx : -1;
}

/* ── 公共接口 ────────────────────────────────────────────────────────────── */

PlayerContext *player_open(const char *filepath)
{
    PlayerContext *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->video_stream = -1;
    ctx->audio_stream = -1;

    /* 打开文件 */
    if (avformat_open_input(&ctx->fmt_ctx, filepath, NULL, NULL) < 0) {
        fprintf(stderr, "Cannot open file: %s\n", filepath);
        free(ctx);
        return NULL;
    }

    /* 读取流信息 */
    if (avformat_find_stream_info(ctx->fmt_ctx, NULL) < 0) {
        fprintf(stderr, "Cannot find stream info\n");
        player_close(ctx);
        return NULL;
    }

    /* 找到最佳视频 / 音频流 */
    ctx->video_stream = find_best_stream(ctx->fmt_ctx, AVMEDIA_TYPE_VIDEO);
    ctx->audio_stream = find_best_stream(ctx->fmt_ctx, AVMEDIA_TYPE_AUDIO);

    /* 打开对应解码器 */
    ctx->video_dec_ctx = open_codec(ctx->fmt_ctx, ctx->video_stream);
    ctx->audio_dec_ctx = open_codec(ctx->fmt_ctx, ctx->audio_stream);

    return ctx;
}

void player_dump_info(const PlayerContext *ctx)
{
    if (!ctx || !ctx->fmt_ctx) return;

    printf("=== Media Info ===\n");
    av_dump_format(ctx->fmt_ctx, 0, ctx->fmt_ctx->url, 0);
    printf("\n");

    if (ctx->video_dec_ctx) {
        AVStream *vs = ctx->fmt_ctx->streams[ctx->video_stream];
        printf("Video : stream #%d  codec=%s  %dx%d  %.2f fps\n",
               ctx->video_stream,
               avcodec_get_name(ctx->video_dec_ctx->codec_id),
               ctx->video_dec_ctx->width,
               ctx->video_dec_ctx->height,
               av_q2d(vs->avg_frame_rate));
    } else {
        printf("Video : (none)\n");
    }

    if (ctx->audio_dec_ctx) {
        printf("Audio : stream #%d  codec=%s  sample_rate=%d  channels=%d\n",
               ctx->audio_stream,
               avcodec_get_name(ctx->audio_dec_ctx->codec_id),
               ctx->audio_dec_ctx->sample_rate,
               ctx->audio_dec_ctx->ch_layout.nb_channels);
    } else {
        printf("Audio : (none)\n");
    }
    printf("==================\n\n");
}

void player_close(PlayerContext *ctx)
{
    if (!ctx) return;
    avcodec_free_context(&ctx->video_dec_ctx);
    avcodec_free_context(&ctx->audio_dec_ctx);
    avformat_close_input(&ctx->fmt_ctx);
    free(ctx);
}

/* ── demux 主循环 ────────────────────────────────────────────────────────── */

int demux_run(PlayerContext *ctx, PacketQueue *video_q, PacketQueue *audio_q)
{
    int ret = 0;

    /*
     * av_packet_alloc 分配一个空包，av_read_frame 向其中填入一帧压缩数据。
     * 读取成功后把包的所有权交给对应队列，再 alloc 一个新包供下次使用。
     * 循环退出时，如果最后一个包未被使用，需要释放。
     */
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) return AVERROR(ENOMEM);

    while ((ret = av_read_frame(ctx->fmt_ctx, pkt)) >= 0) {

        if (pkt->stream_index == ctx->video_stream && video_q) {
            /* ── 视频包 → 视频队列 ──────────────────────────── */
            if (pkt_queue_put(video_q, pkt) < 0) {
                av_packet_free(&pkt);
                return AVERROR(ENOMEM);
            }
        } else if (pkt->stream_index == ctx->audio_stream && audio_q) {
            /* ── 音频包 → 音频队列 ──────────────────────────── */
            if (pkt_queue_put(audio_q, pkt) < 0) {
                av_packet_free(&pkt);
                return AVERROR(ENOMEM);
            }
        } else {
            /* ── 字幕 / 数据流等，直接丢弃 ─────────────────── */
            av_packet_unref(pkt);
            continue;       /* 复用同一个 pkt，不重新 alloc */
        }

        /* 包已入队，分配新包供下一次 av_read_frame 使用 */
        pkt = av_packet_alloc();
        if (!pkt) return AVERROR(ENOMEM);
    }

    /* 循环结束：ret == AVERROR_EOF 是正常终止，其他值是真正的错误 */
    av_packet_free(&pkt);

    if (ret == AVERROR_EOF) ret = 0;

    printf("[demux] finished: %d video packets, %d audio packets\n",
           video_q ? video_q->total_in : 0,
           audio_q ? audio_q->total_in : 0);

    return ret;
}
