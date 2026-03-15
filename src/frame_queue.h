#pragma once

#include <libavutil/frame.h>

/*
 * FrameQueue — 单向链表实现的 AVFrame* FIFO
 *
 * 所有权规则：
 *   put : 调用者把 AVFrame* 的所有权交给队列
 *   get : 返回的 AVFrame* 所有权转移给调用者，用完后 av_frame_free()
 */

typedef struct FrmNode {
    AVFrame        *frame;
    struct FrmNode *next;
} FrmNode;

typedef struct FrameQueue {
    FrmNode *head;
    FrmNode *tail;
    int      nb_frames;     /* 当前队列帧数     */
    int      total_in;      /* 历史入队总数     */
} FrameQueue;

void     frm_queue_init(FrameQueue *q);
void     frm_queue_destroy(FrameQueue *q);

/* 入队：接管 frame 所有权；成功 0，失败 -1 */
int      frm_queue_put(FrameQueue *q, AVFrame *frame);

/* 出队：队空返回 NULL；否则返回帧的所有权 */
AVFrame *frm_queue_get(FrameQueue *q);
