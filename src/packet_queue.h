#pragma once

#include <libavcodec/packet.h>

/*
 * PacketQueue — 单向链表实现的 AVPacket* FIFO
 *
 * 所有权规则：
 *   put : 调用者把 AVPacket* 的所有权交给队列（队列不做额外 clone）
 *   get : 返回的 AVPacket* 所有权转移给调用者，用完后 av_packet_free()
 *
 * 线程安全：当前为单线程版本；后续加 pthread_mutex 即可升级。
 */

typedef struct PktNode {
    AVPacket       *pkt;
    struct PktNode *next;
} PktNode;

typedef struct PacketQueue {
    PktNode *head;          /* 出队端 */
    PktNode *tail;          /* 入队端 */
    int      nb_packets;    /* 当前队列中的包数   */
    int      nb_bytes;      /* 当前队列总字节数   */
    int      total_in;      /* 历史入队总数（统计用） */
} PacketQueue;

/* 初始化（清零即可，不分配堆内存） */
void      pkt_queue_init(PacketQueue *q);

/* 销毁：释放队列中残留的所有包 */
void      pkt_queue_destroy(PacketQueue *q);

/* 入队：接管 pkt 所有权；成功返回 0，失败返回 -1（pkt 不被消耗） */
int       pkt_queue_put(PacketQueue *q, AVPacket *pkt);

/* 出队：队空返回 NULL；否则返回包的所有权（调用者负责 av_packet_free） */
AVPacket *pkt_queue_get(PacketQueue *q);
