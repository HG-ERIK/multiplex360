/* Own-decoder experiment: one real H.264 picture before/after FFmpeg's deblocking, with every filtered edge. */
#ifndef DEBLOCKDUMP_H
#define DEBLOCKDUMP_H

#define DD_W 1920
#define DD_H 1088
#define DD_MAX_EDGES 200000

typedef struct
{
    unsigned char kind;     /* 0 luma vertical edge, 1 luma horizontal, 2 chroma vertical, 3 chroma horizontal */
    unsigned char plane;    /* 0 Y, 1 U, 2 V */
    unsigned short x, y;    /* position of q0 on the edge's first line */
    unsigned char alpha, beta, strong;
    signed char tc[4];      /* tc0 per 4-line segment (luma) / 2-line segment (chroma); -1 = not filtered */
} DdEdge;

typedef struct
{
    int pictType, outputIndex, edgeCount;
    unsigned char before[3][DD_W * DD_H];   /* planes 1 and 2 use DD_W/2 x DD_H/2 */
    unsigned char after[3][DD_W * DD_H];
    DdEdge edges[DD_MAX_EDGES];
} DeblockDump;

struct MotionDump_;
#ifdef __cplusplus
extern "C"
#endif
int DeblockDumpMake( const char* path, int target, DeblockDump* d, struct MotionDump_* md, char* err );

#endif
