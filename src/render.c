#include "render.h"

#include <SDL2/SDL.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>

#include <stdio.h>
#include <stdlib.h>

/* ── 完整结构体（仅在此文件可见）─────────────────────────────────────────── */
struct Renderer {
    SDL_Window        *window;
    SDL_Renderer      *sdl_rend;
    SDL_Texture       *texture;

    int                tex_w;       /* 纹理（窗口内容）宽度 */
    int                tex_h;       /* 纹理（窗口内容）高度 */

    struct SwsContext  *sws_ctx;    /* 像素格式转换上下文（懒初始化） */

    /*
     * YUV420P 中间缓冲区：swscale 把任意格式的 AVFrame 转换到这里，
     * 再由 SDL_UpdateYUVTexture 上传 GPU。
     *
     * 布局（连续内存）：
     *   yuv_buf[0 .. w*h-1]          → Y  平面  (stride = w)
     *   yuv_buf[w*h .. w*h*5/4-1]    → U  平面  (stride = w/2)
     *   yuv_buf[w*h*5/4 .. w*h*3/2-1]→ V  平面  (stride = w/2)
     */
    uint8_t  *yuv_buf;
    uint8_t  *planes[3];
    int       strides[3];
};

/* ── 内部辅助 ─────────────────────────────────────────────────────────────── */
static void renderer_free_inner(Renderer *r)
{
    sws_freeContext(r->sws_ctx);
    free(r->yuv_buf);
    if (r->texture)   SDL_DestroyTexture(r->texture);
    if (r->sdl_rend)  SDL_DestroyRenderer(r->sdl_rend);
    if (r->window)    SDL_DestroyWindow(r->window);
}

/* ── 公共接口 ─────────────────────────────────────────────────────────────── */

Renderer *renderer_create(int w, int h, const char *title)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "[render] SDL_Init: %s\n", SDL_GetError());
        return NULL;
    }

    Renderer *r = calloc(1, sizeof(*r));
    if (!r) return NULL;

    r->tex_w = w;
    r->tex_h = h;

    /* ── 窗口 ──────────────────────────────────────────────────────── */
    r->window = SDL_CreateWindow(
        title,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        w, h,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!r->window) {
        fprintf(stderr, "[render] SDL_CreateWindow: %s\n", SDL_GetError());
        goto fail;
    }

    /* ── 渲染器（GPU 加速，垂直同步）──────────────────────────────── */
    r->sdl_rend = SDL_CreateRenderer(
        r->window, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!r->sdl_rend) {
        /* 退回软件渲染 */
        r->sdl_rend = SDL_CreateRenderer(r->window, -1, 0);
        if (!r->sdl_rend) {
            fprintf(stderr, "[render] SDL_CreateRenderer: %s\n", SDL_GetError());
            goto fail;
        }
    }

    /* 让内容在窗口缩放时保持宽高比 */
    SDL_RenderSetLogicalSize(r->sdl_rend, w, h);

    /* ── 纹理：SDL_PIXELFORMAT_IYUV = YUV420P 平面格式 ────────────── */
    r->texture = SDL_CreateTexture(
        r->sdl_rend,
        SDL_PIXELFORMAT_IYUV,
        SDL_TEXTUREACCESS_STREAMING,
        w, h);
    if (!r->texture) {
        fprintf(stderr, "[render] SDL_CreateTexture: %s\n", SDL_GetError());
        goto fail;
    }

    /* ── YUV420P 中间缓冲区 ────────────────────────────────────────── */
    int y_size = w * h;
    r->yuv_buf = malloc(y_size * 3 / 2);   /* Y + U/4 + V/4 */
    if (!r->yuv_buf) goto fail;

    r->planes[0]  = r->yuv_buf;                    /* Y */
    r->planes[1]  = r->yuv_buf + y_size;            /* U */
    r->planes[2]  = r->yuv_buf + y_size + y_size / 4; /* V */

    r->strides[0] = w;
    r->strides[1] = w / 2;
    r->strides[2] = w / 2;

    return r;

fail:
    renderer_free_inner(r);
    free(r);
    SDL_Quit();
    return NULL;
}

void renderer_destroy(Renderer *r)
{
    if (!r) return;
    renderer_free_inner(r);
    free(r);
    SDL_Quit();
}

int renderer_draw(Renderer *r, AVFrame *frame)
{
    /*
     * ── Step 1：懒初始化 SwsContext ──────────────────────────────────
     *
     * 输入格式（frame->format）直到第一帧才确定，所以在这里按需创建。
     * 如果输入尺寸或格式变化（如流切换），需要销毁重建——简单起见
     * 这里只检测格式，实际项目可加宽高检测。
     */
    if (!r->sws_ctx) {
        r->sws_ctx = sws_getContext(
            frame->width, frame->height, (enum AVPixelFormat)frame->format,
            r->tex_w,     r->tex_h,      AV_PIX_FMT_YUV420P,
            SWS_BILINEAR, NULL, NULL, NULL);
        if (!r->sws_ctx) {
            fprintf(stderr, "[render] sws_getContext failed\n");
            return -1;
        }
    }

    /*
     * ── Step 2：转换像素格式 → YUV420P ──────────────────────────────
     *
     * sws_scale 参数：
     *   srcSliceY=0, srcSliceH=frame->height  → 处理完整帧高度
     *   输出写入 r->planes[] / r->strides[]
     */
    sws_scale(
        r->sws_ctx,
        (const uint8_t * const *)frame->data, frame->linesize,
        0, frame->height,
        r->planes, r->strides);

    /*
     * ── Step 3：上传 YUV 平面到 GPU 纹理 ────────────────────────────
     *
     * SDL_UpdateYUVTexture 分别接受 Y / U / V 平面指针 + 行跨度，
     * 内部把数据拷贝到显存；第二个参数 NULL 表示更新整张纹理。
     */
    if (SDL_UpdateYUVTexture(
            r->texture, NULL,
            r->planes[0], r->strides[0],   /* Y */
            r->planes[1], r->strides[1],   /* U */
            r->planes[2], r->strides[2])   /* V */
        < 0) {
        fprintf(stderr, "[render] SDL_UpdateYUVTexture: %s\n", SDL_GetError());
        return -1;
    }

    /*
     * ── Step 4：渲染到屏幕 ───────────────────────────────────────────
     *
     * RenderClear  → 清除上一帧残影
     * RenderCopy   → 把纹理拉伸到整个逻辑视口（已设置 LogicalSize）
     * RenderPresent→ 交换前/后缓冲区（开了 VSYNC 则会等垂直同步）
     */
    SDL_RenderClear(r->sdl_rend);
    SDL_RenderCopy(r->sdl_rend, r->texture, NULL, NULL);
    SDL_RenderPresent(r->sdl_rend);

    return 0;
}

int renderer_poll_events(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            return 1;
        case SDL_KEYDOWN:
            if (e.key.keysym.sym == SDLK_ESCAPE ||
                e.key.keysym.sym == SDLK_q)
                return 1;
            break;
        default:
            break;
        }
    }
    return 0;
}
