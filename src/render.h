#pragma once

#include <libavutil/frame.h>

/*
 * Renderer — SDL2 窗口 + swscale 转换 + YUV 纹理渲染
 *
 * 使用方式：
 *   r = renderer_create(w, h, title)
 *   loop:
 *     renderer_draw(r, frame)     ← 把解码帧显示到屏幕
 *     renderer_poll_events()      ← 处理退出 / 键盘事件
 *   renderer_destroy(r)
 *
 * 像素格式：render 内部用 swscale 把任意输入格式转为 YUV420P，
 *           再通过 SDL_UpdateYUVTexture 上传 GPU 纹理。
 */

/* 不透明结构体，实现细节隐藏在 render.c */
typedef struct Renderer Renderer;

/* 创建窗口；失败返回 NULL */
Renderer *renderer_create(int w, int h, const char *title);

/* 销毁所有 SDL 资源 */
void      renderer_destroy(Renderer *r);

/*
 * renderer_draw — 把一帧视频显示到窗口
 *   frame : 任意像素格式的已解码帧（swscale 负责转换）
 *   返回 0 正常，-1 出错
 */
int       renderer_draw(Renderer *r, AVFrame *frame);

/*
 * renderer_poll_events — 处理 SDL 事件队列
 *   返回 1 表示用户要退出（关闭窗口 / ESC / Q）
 *   返回 0 继续播放
 */
int       renderer_poll_events(void);
