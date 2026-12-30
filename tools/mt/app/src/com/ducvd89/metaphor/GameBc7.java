// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** One BC7 block (16 bytes) to its 16 points as ARGB, after the public format description (as the owner's Metaphor
 *  reader has it). Android's Java has no decoder of its own for it. */
final class GameBc7 {
    // subsets, partition bits, rotation, selection, colour bits, alpha bits, own low bits, shared low bits, index, index2
    private static final int[][] MODES={{3,4,0,0,4,0,1,0,3,0},{2,6,0,0,6,0,0,1,3,0},{3,6,0,0,5,0,0,0,2,0},{2,6,0,0,7,0,1,0,2,0},
        {1,0,2,1,5,6,0,0,2,3},{1,0,2,0,7,8,0,0,2,2},{1,0,0,0,7,7,1,0,4,0},{2,6,0,0,5,5,1,0,2,0}};
    private static final int[][] WEIGHTS={{0,21,43,64},{0,9,18,27,37,46,55,64},{0,4,9,13,17,21,26,30,34,38,43,47,51,55,60,64}};
    private static final int[] TWO={0xcccc,0x8888,0xeeee,0xecc8,0xc880,0xfeec,0xfec8,0xec80,
        0xc800,0xffec,0xfe80,0xe800,0xffe8,0xff00,0xfff0,0xf000,
        0xf710,0x008e,0x7100,0x08ce,0x008c,0x7310,0x3100,0x8cce,
        0x088c,0x3110,0x6666,0x366c,0x17e8,0x0ff0,0x718e,0x399c,
        0xaaaa,0xf0f0,0x5a5a,0x33cc,0x3c3c,0x55aa,0x9696,0xa55a,
        0x73ce,0x13c8,0x324c,0x3bdc,0x6996,0xc33c,0x9966,0x0660,
        0x0272,0x04e4,0x4e40,0x2720,0xc936,0x936c,0x39c6,0x639c,
        0x9336,0x9cc6,0x817e,0xe718,0xccf0,0x0fcc,0x7744,0xee22};
    private static final int[] THREE={0xaa685050,0x6a5a5040,0x5a5a4200,0x5450a0a8,0xa5a50000,0xa0a05050,0x5555a0a0,0x5a5a5050,
        0xaa550000,0xaa555500,0xaaaa5500,0x90909090,0x94949494,0xa4a4a4a4,0xa9a59450,0x2a0a4250,
        0xa5945040,0x0a425054,0xa5a5a500,0x55a0a0a0,0xa8a85454,0x6a6a4040,0xa4a45000,0x1a1a0500,
        0x0050a4a4,0xaaa59090,0x14696914,0x69691400,0xa08585a0,0xaa821414,0x50a4a450,0x6a5a0200,
        0xa9a58000,0x5090a0a8,0xa8a09050,0x24242424,0x00aa5500,0x24924924,0x24499224,0x50a50a50,
        0x500aa550,0xaaaa4444,0x66660000,0xa5a0a5a0,0x50a050a0,0x69286928,0x44aaaa44,0x66666600,
        0xaa444444,0x54a854a8,0x95809580,0x96969600,0xa85454a8,0x80959580,0xaa141414,0x96960000,
        0xaaaa1414,0xa05050a0,0xa0a5a5a0,0x96000000,0x40804080,0xa9a8a9a8,0xaaaaaa44,0x2a4a5254};
    private static final int[] ANCHOR_TWO={15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
        15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15};
    private static final int[][] ANCHOR_THREE={{3,3,15,15,8,3,15,15,8,8,6,6,6,5,3,3,3,3,8,15,3,3,6,10,5,8,8,6,8,5,15,15,
        8,15,3,5,6,10,8,15,15,3,15,5,15,15,15,15,3,15,5,5,5,8,5,10,5,10,8,13,15,12,3,3},
        {15,8,8,3,15,15,3,8,15,15,15,15,15,15,15,8,15,8,15,3,15,8,15,8,3,15,6,10,15,15,10,8,
        15,3,15,10,10,8,9,10,6,15,8,15,3,6,6,8,15,3,15,15,15,15,15,15,15,15,15,15,3,15,15,8}};

    private static final class Bits {
        long low, high;
        int take(int n) {
            if (n==0) return 0;
            int v=(int)(low&((1L<<n)-1));
            low=low>>>n|high<<(64-n); high>>>=n;
            return v;
        }
    }

    /** A reserved block is transparent black, as the format says. */
    static void decode(byte[] d,int at,int[] out) {
        int mode=Integer.numberOfTrailingZeros(d[at]&255|256);
        if (mode>7) { java.util.Arrays.fill(out,0); return; }
        int[] m=MODES[mode];
        Bits b=new Bits();
        for (int i=7;i>=0;--i) { b.low=b.low<<8|(d[at+i]&255); b.high=b.high<<8|(d[at+8+i]&255); }
        b.take(mode+1);
        int subsets=m[0], partition=b.take(m[1]), rotation=b.take(m[2]), select=b.take(m[3]), ends=subsets*2, index=m[8], index2=m[9];
        int[][] e=new int[ends][4];
        for (int c=0;c<4;++c) for (int[] end:e) end[c]=b.take(c<3 ? m[4] : m[5]);
        int[] low=new int[ends];
        if (m[6]!=0) for (int i=0;i<ends;++i) low[i]=b.take(1);
        else if (m[7]!=0) for (int s=0;s<subsets;++s) low[2*s+1]=low[2*s]=b.take(1);
        for (int i=0;i<ends;++i) for (int c=0;c<4;++c) {
            int n=c<3 ? m[4] : m[5];
            if (n==0) { e[i][c]=255; continue; }
            int x=e[i][c];
            if (m[6]!=0 || m[7]!=0) { x=x<<1|low[i]; ++n; }
            x=x<<(8-n)&255;
            e[i][c]=x|x>>n;
        }
        int[] first=new int[16], second=new int[16], group=new int[16];
        for (int p=0;p<16;++p) {
            group[p]=subsets==1 ? 0 : subsets==2 ? TWO[partition]>>p&1 : THREE[partition]>>>(2*p)&3;
            boolean anchor=group[p]==0 ? p==0 : subsets==2 ? p==ANCHOR_TWO[partition] : p==ANCHOR_THREE[group[p]-1][partition];
            first[p]=b.take(index-(anchor ? 1 : 0));
        }
        if (index2>0) for (int p=0;p<16;++p) second[p]=b.take(index2-(p==0 ? 1 : 0));
        int[] v=new int[4];
        for (int p=0;p<16;++p) {
            int one=WEIGHTS[index-2][first[p]], two=index2>0 ? WEIGHTS[index2-2][second[p]] : one;
            int colour=select!=0 && index2>0 ? two : one, alpha=select!=0 || index2==0 ? one : two;
            int[] a=e[2*group[p]], z=e[2*group[p]+1];
            for (int c=0;c<4;++c) { int w=c<3 ? colour : alpha; v[c]=((64-w)*a[c]+w*z[c]+32)>>6; }
            if (rotation>0) { int t=v[3]; v[3]=v[rotation-1]; v[rotation-1]=t; }
            out[p]=v[3]<<24|v[0]<<16|v[1]<<8|v[2];
        }
    }
}
