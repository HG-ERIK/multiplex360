/* Own-decoder experiment: FFmpeg's motion compensation of one picture, per 4x4 luma block, with the reference
   pictures and FFmpeg's prediction (before the residual is added) for checking a GPU version bit for bit. */
#ifndef MOTIONDUMP_H
#define MOTIONDUMP_H

#include "DeblockDump.h"

#define MD_MBS ( ( DD_W / 16 ) * ( DD_H / 16 ) )
#define MD_MAXB ( MD_MBS * 16 )
#define MD_MAXREF 7
#define MD_REFSIZE ( DD_W * DD_H * 3 / 2 )   /* Y, then U, then V (DD_W/2 x DD_H/2 each) */

typedef struct
{
    /* Final per-plane combination: out = clip( floor( ( p0 * w0 + p1 * w1 + offset ) / 2^shift ) ).
       mode 0: one prediction as is, 1: ( p0 + p1 + 1 ) >> 1, 2: weighted (formula above). */
    short mode, shift, w0, w1, offset;
} MdWeight;

typedef struct
{
    unsigned short x, y;        /* luma position of the 4x4 block */
    signed char ref[2];         /* index into the dumped references, -1 = list not used */
    short mv[2][2];             /* quarter-pel motion vector per list */
    MdWeight wt[3];             /* Y, U, V */
} MdBlock;

typedef struct MotionDump_
{
    int blockCount, refCount, useWeight, useWeightChroma;
    unsigned char interMb[MD_MBS];
    MdBlock blocks[MD_MAXB];
    unsigned char pred[3][DD_W * DD_H];
    unsigned char refs[MD_MAXREF][MD_REFSIZE];
} MotionDump;

#endif
