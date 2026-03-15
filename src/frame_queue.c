#include "frame_queue.h"

#include <stdlib.h>

void frm_queue_init(FrameQueue *q)
{
    q->head      = NULL;
    q->tail      = NULL;
    q->nb_frames = 0;
    q->total_in  = 0;
}

void frm_queue_destroy(FrameQueue *q)
{
    AVFrame *f;
    while ((f = frm_queue_get(q)) != NULL)
        av_frame_free(&f);
}

int frm_queue_put(FrameQueue *q, AVFrame *frame)
{
    FrmNode *node = malloc(sizeof(FrmNode));
    if (!node) return -1;

    node->frame = frame;
    node->next  = NULL;

    if (q->tail)
        q->tail->next = node;
    else
        q->head = node;
    q->tail = node;

    q->nb_frames++;
    q->total_in++;
    return 0;
}

AVFrame *frm_queue_get(FrameQueue *q)
{
    FrmNode *node = q->head;
    if (!node) return NULL;

    q->head = node->next;
    if (!q->head)
        q->tail = NULL;

    AVFrame *f = node->frame;
    q->nb_frames--;
    free(node);
    return f;
}
