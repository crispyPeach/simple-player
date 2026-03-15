#pragma once

#include <libavutil/frame.h>

/*
 * AudioOutput — SDL2 音频输出 + swresample 重采样
 *
 * 输入：任意采样率 / 声道数 / 采样格式的 AVFrame（由解码器产出）
 * 输出：S16 Stereo 44100 Hz，通过 SDL_QueueAudio 推送到声卡
 *
 * 使用方式：
 *   ao = audio_output_create()
 *   loop: audio_output_push_frame(ao, frame)
 *   audio_output_drain(ao)   ← 等待声卡播完剩余数据
 *   audio_output_destroy(ao)
 */

typedef struct AudioOutput AudioOutput;

/* 打开 SDL 音频设备；失败返回 NULL */
AudioOutput *audio_output_create(void);

/* 关闭设备，释放资源 */
void         audio_output_destroy(AudioOutput *ao);

/*
 * audio_output_push_frame — 重采样一帧并推入 SDL 音频队列
 *   返回实际输出的采样数（>=0），或负值错误码
 */
int          audio_output_push_frame(AudioOutput *ao, AVFrame *frame);

/*
 * audio_output_drain — 阻塞直到 SDL 队列播放完毕
 *   用于文件播放结束时等待尾音消失
 */
void         audio_output_drain(AudioOutput *ao);
