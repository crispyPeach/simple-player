#include "packet_queue.h"

#include <stdlib.h>

void pkt_queue_init(PacketQueue *q)
{
    q->head       = NULL;
    q->tail       = NULL;
    q->nb_packets = 0;
    q->nb_bytes   = 0;
    q->total_in   = 0;
}

void pkt_queue_destroy(PacketQueue *q)
{
    AVPacket *pkt;
    while ((pkt = pkt_queue_get(q)) != NULL)
        av_packet_free(&pkt);
}

int pkt_queue_put(PacketQueue *q, AVPacket *pkt)
{
    PktNode *node = malloc(sizeof(PktNode));
    if (!node) return -1;

    node->pkt  = pkt;
    node->next = NULL;

    if (q->tail)
        q->tail->next = node;
    else
        q->head = node;     /* 队列原本为空 */
    q->tail = node;

    q->nb_packets++;
    q->nb_bytes += pkt->size;
    q->total_in++;
    return 0;
}

AVPacket *pkt_queue_get(PacketQueue *q)
{
    PktNode *node = q->head;
    if (!node) return NULL;

    q->head = node->next;
    if (!q->head)
        q->tail = NULL;     /* 队列已空 */

    AVPacket *pkt = node->pkt;
    q->nb_packets--;
    q->nb_bytes -= pkt->size;
    free(node);
    return pkt;
}
