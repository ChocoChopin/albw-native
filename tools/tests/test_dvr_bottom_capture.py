#!/usr/bin/env python3
"""Compile the exact production paired-readback helpers against a mock GL owner.

Verifies source/destination FBO order, bounded frame selection, pack-state
restoration and GL error propagation. Does not simulate the scan shader.
"""
import os
import pathlib
import subprocess
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[2]
PREFIX = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned GLuint;
typedef unsigned GLenum;
typedef int GLint;
enum { GL_PACK_ALIGNMENT=0x0D05, GL_RGBA=0x1908, GL_UNSIGNED_BYTE=0x1401,
    GL_NO_ERROR=0, GL_TEXTURE_2D=0x0de1, GL_TEXTURE_MIN_FILTER=0x2801,
    GL_TEXTURE_MAG_FILTER=0x2800, GL_TEXTURE_WRAP_S=0x2802, GL_TEXTURE_WRAP_T=0x2803,
    GL_READ_FRAMEBUFFER=0x8ca8, GL_FRAMEBUFFER_COMPLETE=0x8cd5 };
typedef struct { unsigned w,h,tex,fbo; } Surface;
typedef struct { int valid; Surface *img; uintptr_t mem; } Display;
static struct { size_t ndisp; Display disp[2]; unsigned scale; } R;
static unsigned sph(const Surface *s) { return s->h; }
static long g_plat_frames;
static bool g_replay_violation;
static int align=8,row=999,skip_rows=3,skip_pixels=5,pbo=77;
static unsigned read_fbo=31,reads,inject_error,error;
static void glGetIntegerv(GLenum p,GLint *v){
    switch(p){case 0x88ed:*v=pbo;break;case 0x0d05:*v=align;break;
    case 0x0d02:*v=row;break;case 0x0d03:*v=skip_rows;break;
    case 0x0d04:*v=skip_pixels;break;default:abort();}
}
static void glBindBuffer(GLenum t,GLuint v){assert(t==0x88eb);pbo=(int)v;}
static void glPixelStorei(GLenum p,GLint v){
    switch(p){case 0x0d05:align=v;break;case 0x0d02:row=v;break;
    case 0x0d03:skip_rows=v;break;case 0x0d04:skip_pixels=v;break;default:abort();}
}
static void glReadPixels(int x,int y,unsigned w,unsigned h,GLenum fmt,GLenum type,void *buf){
    assert(!x&&!y&&fmt==GL_RGBA&&type==GL_UNSIGNED_BYTE);
    assert(!pbo&&align==1&&!row&&!skip_rows&&!skip_pixels);
    assert(read_fbo==31||read_fbo==41);
    memset(buf,read_fbo==31?0x12:0x34,(size_t)w*h*4);++reads;
    if(inject_error){error=0x502;inject_error=0;}
}
static GLenum gl_err_drain(void){unsigned e=error;error=0;return e;}
static void rgl_get_tex_param_iv(GLenum t,GLenum p,GLint *v){
    assert(t==GL_TEXTURE_2D);
    *v=p==GL_TEXTURE_MIN_FILTER||p==GL_TEXTURE_MAG_FILTER?0x2601:0x812f;
}
static void glBindFramebuffer(GLenum t,GLuint f){assert(t==GL_READ_FRAMEBUFFER);read_fbo=f;}
static GLenum glCheckFramebufferStatus(GLenum t){assert(t==GL_READ_FRAMEBUFFER&&read_fbo==41);return GL_FRAMEBUFFER_COMPLETE;}
'''
SUFFIX = r'''
static void pack_unchanged(void){assert(pbo==77&&align==8&&row==999&&skip_rows==3&&skip_pixels==5);}
int main(void){
    inject_error=1;
    assert(!dvr_bottom_pair_pam("error.pam",2,2));
    assert(g_replay_violation&&!error);pack_unchanged();
    g_replay_violation=false;reads=0;
    static Surface s={240,320,21,41};
    R.scale=1;R.ndisp=1;R.disp[0]=(Display){1,&s,0x1f100000};
    for(g_plat_frames=9;g_plat_frames<=14;g_plat_frames++){
        dvr_bottom_pair_capture(31,21,22,400,240,320,160,120);
        dvr_bottom_pair_capture(31,21,22,400,240,320,160,120);
        pack_unchanged();assert(read_fbo==31);
    }
    assert(reads==6&&!g_replay_violation);
    puts("PASS: exact helper, GL error propagated, three unique paired reads, pack/FBO state restored");
    return 0;
}
'''


def main():
    source = (ROOT/'native/render/render.c').read_text()
    a = source.index('static int dvr_bottom_pair_pam(')
    b = source.index('/* Third exchange plane:', a)
    assert source.count('if(bottom)dvr_bottom_pair_capture(fbo,src,dst,w,h,width,x,y);') == 1
    with tempfile.TemporaryDirectory(prefix='dvr-bottom-capture-') as tmp:
        d = pathlib.Path(tmp)
        c = d/'capture.c'
        exe = d/('capture.exe' if os.name == 'nt' else 'capture')
        c.write_text(PREFIX+source[a:b]+SUFFIX)
        subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-Wall','-Wextra','-Werror',str(c),'-o',str(exe)],check=True)
        r = subprocess.run([str(exe)],cwd=d,env={**os.environ,'ALBW_DVR_BOTTOM_PAIR_AT':'10'},capture_output=True,text=True,check=True)
        print(r.stdout,end='')
        print(r.stderr,end='')
        assert not (d/'error.pam').exists()
        assert len(list(d.glob('dvr-bottom-pair-*.pam')))==6
        for f in (10,11,12):
            for kind,w,h,byte in (('panel',400,240,0x12),('source',240,320,0x34)):
                data = (d/f'dvr-bottom-pair-{f}-{kind}.pam').read_bytes().split(b'ENDHDR\n',1)[1]
                assert data == bytes([byte])*(w*h*4)
        assert r.stderr.count('written=1/1')==3


if __name__=='__main__':
    main()
