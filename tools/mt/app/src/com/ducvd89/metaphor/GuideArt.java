// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import com.ducvd89.metaphor.GuidePages.Painter;

import static com.ducvd89.metaphor.GuidePages.WHITE;
import static com.ducvd89.metaphor.GuidePages.VEIL;
import static com.ducvd89.metaphor.GuidePages.WIDTH;

/** The forms the guide and the app's pages share, drawn by our own code: brush strokes, torn paper strips, ink boxes. */
final class GuideArt {
    private GuideArt() {}


    static float ease(float x) { x=Math.max(0,Math.min(1,x)); return x*x*(3-2*x); }
    /** The same small unevenness every time: -1 to 1 for a number. */
    static float rough(int n) { int h=n*0x9E3779B1; h^=h>>>15; h*=0x85EBCA6B; h^=h>>>13; return (h&1023)/511.5f-1; }
    static int alpha(int color,int a) { return color&0xffffff | a<<24; }

    /** A stroke of a broad brush from left to right: ragged edges, dry hairs at its end. */
    static void stroke(Painter p,float x,float y,float w,float h,int color,int seed) {
        final int n=22;
        float[] xy=new float[4*(n+1)];
        for (int i=0;i<=n;++i) {
            float t=i/(float)n, thin=1-0.35f*t*t*t;
            xy[2*i]=x+w*t; xy[2*i+1]=y+h*(1-thin)/2+rough(seed+i)*h*0.11f;
            int j=2*n+1-i;
            xy[2*j]=x+w*t+(i==n ? h*0.45f : i==0 ? -h*0.3f : 0); xy[2*j+1]=y+h-h*(1-thin)/2+rough(seed+99+i)*h*0.13f;
        }
        p.shape(xy,color);
        for (int i=0;i<5;++i) {       // hairs
            float yy=y+h*(0.15f+0.17f*i)+rough(seed+200+i)*h*0.05f, from=x+w-h*0.4f;
            p.line(from,yy,from+h*(0.6f+0.5f*(rough(seed+300+i)+1)),yy+rough(seed+400+i)*2,Math.max(1,h*0.045f),color);
        }
    }
    /** A strip of paper torn at both ends. */
    static void strip(Painter p,float x,float y,float w,float h,int color,int seed) {
        final int n=5;
        float[] xy=new float[4*(n+1)];
        for (int i=0;i<=n;++i) {
            float t=i/(float)n;
            xy[2*i]=x+w+rough(seed+i)*5+(0.5f-t)*h*0.3f; xy[2*i+1]=y+h*t;
            xy[2*(n+1)+2*i]=x+rough(seed+50+i)*5+(t-0.5f)*h*0.3f; xy[2*(n+1)+2*i+1]=y+h*(1-t);
        }
        p.shape(xy,color);
    }
    /** A box of black ink, leaning, with fine white lines that run past its corners. */
    static void inkBox(Painter p,float x,float y,float w,float h,int seed) {
        float k=Math.min(18,h*0.14f);
        p.shape(new float[]{x+k,y+rough(seed)*2, x+w,y+2+rough(seed+1)*2, x+w-k,y+h+rough(seed+2)*2, x,y+h-2+rough(seed+3)*2},VEIL);
        int fine=0xb0f4f1e8;
        p.line(x+k-14,y+3,x+w*0.66f,y+4,1,fine);
        p.line(x+w*0.3f,y+h-4,x+w-k+22,y+h-5,1,fine);
        p.line(x+k+5,y-7,x+5,y+h*0.55f,1,fine);
        p.line(x+w-4,y+h*0.4f,x+w-k-6,y+h+8,1,fine);
    }
    static void diamond(Painter p,float cx,float cy,float r,int color) {
        p.shape(new float[]{cx,cy-r, cx+r*0.7f,cy, cx,cy+r, cx-r*0.7f,cy},color);
    }
    static void blot(Painter p,float cx,float cy,float r,int seed,int color) {
        float[] xy=new float[96];
        for (int i=0;i<48;++i) {
            double a=Math.PI*2*i/48;
            float q=r*(0.78f+0.22f*rough(seed+i)+(rough(seed+500+i)>0.82f ? 0.7f : 0));
            xy[2*i]=cx+(float)Math.cos(a)*q; xy[2*i+1]=cy+(float)Math.sin(a)*q*0.75f;
        }
        p.shape(xy,color);
        for (int i=0;i<34;++i) {
            double a=Math.PI*(1+rough(seed+600+i));
            float d=r*(1.1f+1.4f*Math.abs(rough(seed+700+i))), q=0.5f+2.2f*Math.abs(rough(seed+800+i)*rough(seed+900+i));
            p.box(cx+(float)Math.cos(a)*d,cy+(float)Math.sin(a)*d*0.75f,2*q,2*q,q,color);
        }
    }
    /** The grain of old paper. */
    static void grain(Painter p,float height) {
        for (int i=0;i<900;++i) {
            float x=(rough(3*i+1)+1)*WIDTH/2, y=(rough(3*i+2)+1)*height/2, q=0.3f+0.9f*Math.abs(rough(3*i));
            p.box(x,y,q*2,q*1.4f,q,i%3==0 ? 0x30000000 : 0x1ceae0c6);
        }
    }
    /** An engraved sun with long and short rays. */
    static void sun(Painter p,float cx,float cy,float r,int color) {
        p.arc(cx,cy,r*0.45f,0,360,1.4f,color);
        for (int i=0;i<16;++i) {
            double a=Math.PI*i/8;
            float to=i%2==0 ? r : r*0.72f, c=(float)Math.cos(a), n=(float)Math.sin(a);
            p.line(cx+c*r*0.55f,cy+n*r*0.55f,cx+c*to,cy+n*to,i%4==0 ? 2 : 1,color);
        }
    }

    /** A stroke of a broad brush nearly out of paint, `angle` degrees from level: bristle by bristle. */
    static void dry(Painter p,float x,float y,float length,float width,float angle,int color,int seed) {
        p.turn(angle,x+length/2,y);
        int bristles=(int)(width/1.7f);
        for (int i=0;i<bristles;++i) {
            float t=i/(float)bristles-0.5f, edge=1-Math.abs(t)*1.3f;
            float from=x+(rough(seed*31+i)+1)*22*(1-edge), to=x+length-(rough(seed*37+i)+1)*length*0.14f*(1.4f-edge);
            float yy=y+t*width+rough(seed*41+i)*1.2f, thick=1.1f+1.5f*Math.abs(rough(seed*43+i));
            p.line(from,yy,to,yy+rough(seed*47+i)*2.5f,thick,color);
            if (i%3==0) p.line(to+3,yy,to+8+18*Math.abs(rough(seed*53+i)),yy+rough(seed*59+i)*2,thick*0.6f,color);
        }
        p.unclip();
    }
    /** Paper with one torn edge from (xy[0],xy[1]) to (xy[2],xy[3]), closed by the corner (cx,cy). */
    static void torn(Painter p,float[] xy,int color,int seed,float cx,float cy) {
        final int n=44;
        float[] out=new float[2*(n+1)+2];
        float dx=xy[2]-xy[0], dy=xy[3]-xy[1], length=(float)Math.hypot(dx,dy);
        for (int i=0;i<=n;++i) {
            float t=i/(float)n, jag=i==0 || i==n ? 0 : rough(seed+i)*5+rough(seed+100+i/4)*9;
            out[2*i]=xy[0]+dx*t-dy/length*jag; out[2*i+1]=xy[1]+dy*t+dx/length*jag;
        }
        out[2*n+2]=cx; out[2*n+3]=cy;
        p.shape(out,color);
    }

    // ---------------------------------------------------------------- what the moves are painted with (GuideStage)

    /** A colour lighter (k above 1) or darker. */
    static int shade(int color,float k) {
        int r=Math.min(255,Math.round((color>>16&255)*k)), g=Math.min(255,Math.round((color>>8&255)*k)), b=Math.min(255,Math.round((color&255)*k));
        return color&0xff000000 | r<<16 | g<<8 | b;
    }
    /** rough() without its steps: neighbours are alike. */
    static float smooth(int seed,float x) {
        int i=(int)Math.floor(x); float t=x-i; t=t*t*(3-2*t);
        return rough(seed+i)*(1-t)+rough(seed+i+1)*t;
    }
    /** A broad brush full of thick paint, left to right, bristle by bristle: clumps of lighter and darker paint, bare
     *  streaks, ragged sides and start, an end that runs dry. `dry` 0: the paint lasts to the end, 1: it breaks up early. */
    static void brush(Painter p,float x,float y,float w,float h,int color,float dry,int seed) {
        int n=Math.max(5,(int)(h/1.35f)), k=(int)Math.max(8,Math.min(26,w/34));
        float thick=h/n, bow=h*0.07f;
        for (int i=0;i<n;++i) {
            float t=i/(float)(n-1), rim=Math.abs(t-0.5f)*2, edge=rim*rim*rim, clump=smooth(seed,i/7f), fine=rough(seed+300+i);
            float from=x+h*(0.30f*(0.5f+0.5f*clump)+0.10f*rough(seed+77+i)+0.22f*edge)*Math.min(1,60/h+0.35f);
            float to=x+w-h*(0.35f+0.9f*dry)*(0.45f+0.45f*smooth(seed+900,i/5f)+0.18f*rough(seed+940+i)+0.5f*edge)*Math.min(1,90/h+0.3f);
            float light=1+0.15f*smooth(seed+400,i/9f)+0.05f*fine, at=y+(i+0.5f)*thick, gone=1-dry*(0.45f+0.30f*smooth(seed+500,i/4f));
            float bare=0.03f+0.10f*dry+0.38f*edge;                       // how likely it touches no paper here
            for (int j=0;j<k;++j) {
                float a=j/(float)k, b=(j+1)/(float)k;
                float skip=bare+Math.max(0,a-gone)*2.4f;
                if ((smooth(seed+17*(i/2),j*0.8f)+0.35f*rough(seed+29*i+j)+1.35f)/2.7f<skip) continue;
                float sway=edge*h*0.05f*(t<0.5f ? -1 : 1), y1=at+bow*(float)Math.sin(a*2.6f+0.5f)+sway*smooth(seed+40+(t<0.5f ? 0 : 60),a*7), y2=at+bow*(float)Math.sin(b*2.6f+0.5f)+sway*smooth(seed+40+(t<0.5f ? 0 : 60),b*7);
                p.line(from+(to-from)*a-0.5f,y1,from+(to-from)*b+0.5f,y2,thick*(1.55f-0.7f*Math.max(0,a-gone)),shade(color,light+0.05f*smooth(seed+640+i/3,a*5)));
            }
            if (i%4==0) {                    // single hairs run on
                float l=h*0.4f*Math.abs(rough(seed+600+i))*Math.min(1,90/h);
                p.line(to,at+bow*0.2f,to+l,at+bow*0.1f+rough(seed+700+i)*2,thick*0.6f,shade(color,light));
            }
        }
    }
    /** Ink thrown at the paper: a soft uneven body, thin arms that end in drops, and many small drops flung further out. */
    static void splash(Painter p,float cx,float cy,float r,int color,int seed) {
        final int n=140;
        float[] xy=new float[2*n];
        for (int i=0;i<n;++i) {
            double a=Math.PI*2*i/n;
            float round=i*18f/n, q=r*(0.33f+0.10f*smoothRound(seed,round,18)+0.05f*smoothRound(seed+50,round*3,54)+0.012f*rough(seed+2000+i));
            xy[2*i]=cx+(float)Math.cos(a)*q; xy[2*i+1]=cy+(float)Math.sin(a)*q;
        }
        p.shape(xy,color);
        for (int i=0;i<58;++i) {             // arms: broad at the body, thin as a hair further out, seldom a drop at the end
            double a=Math.PI*(1+rough(seed+100+i));
            float reach=Math.abs(rough(seed+190+i)*rough(seed+260+i)), from=r*0.26f, to=r*(0.40f+0.55f*reach), wide=r*(0.034f-0.022f*reach)*(0.6f+0.6f*Math.abs(rough(seed+330+i)));
            float dx=(float)Math.cos(a), dy=(float)Math.sin(a), bend=rough(seed+400+i)*r*0.03f, m=from+(to-from)*0.45f, mx=cx+dx*m-dy*bend, my=cy+dy*m+dx*bend, ex=cx+dx*to, ey=cy+dy*to;
            p.shape(new float[]{cx+dx*from-dy*wide*2.4f,cy+dy*from+dx*wide*2.4f, mx-dy*wide*0.6f,my+dx*wide*0.6f, ex,ey, mx+dy*wide*0.6f,my-dx*wide*0.6f, cx+dx*from+dy*wide*2.4f,cy+dy*from-dx*wide*2.4f},color);
            float q=r*0.011f*(0.4f+Math.abs(rough(seed+470+i)));
            for (int j=0;j<4;++j,q*=0.72f) {           // what flew on from it
                float d=to+r*0.05f*j*(1+rough(seed+540+5*i+j));
                if (d<r*0.98f) p.shape(new float[]{cx+dx*(d-3*q),cy+dy*(d-3*q), cx+dx*d-dy*q,cy+dy*d+dx*q, cx+dx*(d+q),cy+dy*(d+q), cx+dx*d+dy*q,cy+dy*d-dx*q},color);
            }
        }
        for (int i=0;i<46;++i) {             // where the paint lies thick, and where the paper shows
            float x=cx+rough(seed+1600+i)*r*0.26f, y=cy+rough(seed+1700+i)*r*0.26f, l=r*(0.05f+0.13f*Math.abs(rough(seed+1800+i)));
            p.line(x-l,y+l*0.2f,x+l,y-l*0.2f,r*0.007f*(1+Math.abs(rough(seed+1900+i))),i%3==0 ? shade(color,1.16f) : shade(color,0.84f));
        }
        for (int i=0;i<150;++i) {
            double a=Math.PI*(1+rough(seed+600+i));
            float far=Math.abs(rough(seed+800+i)), d=r*(0.40f+0.56f*far), q=r*(0.003f+0.022f*Math.abs(rough(seed+1000+i)*rough(seed+1200+i)*rough(seed+1400+i))*(1.4f-far));
            p.box(cx+(float)Math.cos(a)*d-q,cy+(float)Math.sin(a)*d-q,2*q,2*q,q,color);
        }
    }
    private static float smoothRound(int seed,float x,int around) {
        int i=(int)Math.floor(x); float t=x-i; t=t*t*(3-2*t);
        return rough(seed+i%around)*(1-t)+rough(seed+(i+1)%around)*t;
    }
    /** The plate of an astrolabe: circles, a scale of `marks` ticks, longer every fifth, thin chords. */
    static void plate(Painter p,float c,float r,int marks,int color,int faint) {
        p.arc(c,c,r,0,360,1.6f,color);
        p.arc(c,c,r*0.955f,0,360,0.8f,faint);
        p.arc(c,c,r*0.80f,0,360,0.8f,color);
        for (int i=0;i<marks*2;++i) {
            double a=Math.PI*i/marks;
            float x=(float)Math.cos(a), y=(float)Math.sin(a), in=i%10==0 ? 0.80f : i%2==0 ? 0.90f : 0.93f;
            p.line(c+x*r*in,c+y*r*in,c+x*r*0.955f,c+y*r*0.955f,i%10==0 ? 2 : 1,i%2==0 ? color : faint);
            if (i%10==0) diamond(p,c+x*r*0.76f,c+y*r*0.76f,r*0.022f,color);
        }
        for (int i=0;i<3;++i) {
            double a=Math.PI*(0.13+i/3.0), b=a+Math.PI*0.86;
            p.line(c+(float)Math.cos(a)*r*1.03f,c+(float)Math.sin(a)*r*1.03f,c+(float)Math.cos(b)*r*1.03f,c+(float)Math.sin(b)*r*1.03f,0.8f,faint);
        }
    }
    /** Its star plate: a circle off the middle, a band between two more, pointers like thorns. */
    static void rete(Painter p,float c,float r,int color,int faint) {
        p.arc(c+r*0.22f,c,r*0.62f,0,360,1.4f,color);
        p.arc(c+r*0.22f,c,r*0.54f,0,360,0.7f,faint);
        p.arc(c,c,r*0.97f,20,130,1.2f,color);
        p.arc(c,c,r*0.97f,190,110,1.2f,color);
        p.arc(c,c,r*0.34f,0,360,0.8f,color);
        for (int i=0;i<9;++i) {
            double a=Math.PI*2*(i+0.4*rough(40+i))/9;
            float x=(float)Math.cos(a), y=(float)Math.sin(a), from=r*(0.40f+0.1f*(i%3)), to=r*(0.78f+0.16f*(i%2));
            p.shape(new float[]{c+x*from-y*r*0.02f,c+y*from+x*r*0.02f, c+x*to,c+y*to, c+x*from+y*r*0.02f,c+y*from-x*r*0.02f},color);
        }
    }
    /** The front of a wet brush: full between a third and a half of its width, hairs before and behind; a few in `glint`. */
    static void tip(Painter p,float w,float h,int color,int glint,int seed) {
        int n=(int)(h/1.3f);
        for (int i=0;i<n;++i) {
            float back=w*(0.17f+0.12f*smooth(seed+150,i/5f)+0.09f*rough(seed+170+i)), reach=w*(0.60f+0.13f*smooth(seed,i/6f)+0.08f*rough(seed+60+i)), y=(i+0.5f)*h/n;
            int tone=shade(color,1+0.16f*smooth(seed+300,i/7f)+0.05f*rough(seed+330+i));
            p.line(back,y,reach,y,h/n*1.5f,tone);
            if (i%2==0) p.line(reach,y,reach+w*0.24f*Math.abs(rough(seed+400+i)*rough(seed+450+i)),y,h/n*0.8f,tone);
            if (i%3==0) p.line(back-w*0.16f*Math.abs(rough(seed+500+i)),y,back,y,h/n*0.7f,tone);
            if (rough(seed+620+i)>0.86f) p.line(w*(0.40f+0.12f*rough(seed+550+i)),y,reach+w*0.10f*Math.abs(rough(seed+590+i)),y,h/n*0.9f,glint);
        }
    }
    private static final float[] SLASH=new float[8];
    /** A stroke of a pen drawn fast: thick in the middle, sharp at both ends; only its part from `a` to `b` (0 to 1). */
    static void slash(Painter p,float x1,float y1,float x2,float y2,float width,float a,float b,int color) {
        if (b<=a) return;
        float dx=x2-x1, dy=y2-y1, l=(float)Math.hypot(dx,dy), m=a+(b-a)*0.45f, nx=-dy/l*width/2, ny=dx/l*width/2;
        float[] s=SLASH;
        synchronized (s) {                   // the paintings may be made on another thread meanwhile
            s[0]=x1+dx*a; s[1]=y1+dy*a; s[2]=x1+dx*m+nx; s[3]=y1+dy*m+ny;
            s[4]=x1+dx*b; s[5]=y1+dy*b; s[6]=x1+dx*m-nx*0.7f; s[7]=y1+dy*m-ny*0.7f;
            p.shape(s,color);
        }
    }
}
