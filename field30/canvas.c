/* SPDX-License-Identifier: MIT
 * GL 2.1 panels and textured sprites. Readbacks are outside the timed region. */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { W = 1600, H = 768 };
static Display *display;
static Window win;
static GLuint flat, over, sprite;
static GLint rgb, rgba;
static int canvas, cards, icons;

static int64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static GLuint compile(GLenum type, const char *text)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &text, NULL);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    assert(ok);
    return s;
}
static GLuint program(const char *fs, int tex)
{
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER,
        tex ? "#version 120\nvarying vec2 tc;void main(){gl_Position=gl_Vertex;tc=gl_MultiTexCoord0.xy;}"
            : "#version 120\nvoid main(){gl_Position=gl_Vertex;}"));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    assert(ok);
    return p;
}
static void setup(void)
{
    display = XOpenDisplay(NULL);
    assert(display);
    int scr = DefaultScreen(display);
    assert(DisplayWidth(display,scr)==W && DisplayHeight(display,scr)==H);
    int opts[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    XVisualInfo *vi = glXChooseVisual(display, scr, opts);
    assert(vi && vi->depth==24);
    Window root = RootWindow(display, scr);
    XSetWindowAttributes attr = {.colormap=XCreateColormap(display,root,vi->visual,AllocNone),
                                 .override_redirect=True, .border_pixel=0};
    win = XCreateWindow(display,root,0,0,W,H,0,vi->depth,InputOutput,vi->visual,
                        CWColormap|CWBorderPixel|CWOverrideRedirect,&attr);
    XMapRaised(display,win);
    XSync(display,False);
    GLXContext ctx = glXCreateContext(display,vi,NULL,True);
    assert(ctx && glXIsDirect(display,ctx) && glXMakeCurrent(display,win,ctx));
    assert(strstr((const char *)glGetString(GL_RENDERER),"SGX535"));
    PFNGLXSWAPINTERVALEXTPROC interval =
        (PFNGLXSWAPINTERVALEXTPROC)glXGetProcAddress((const GLubyte *)"glXSwapIntervalEXT");
    assert(interval);
    interval(display,win,0);
    flat=program("#version 120\nuniform vec3 c; void main(){gl_FragColor=vec4(c,1.0);}",0);
    over=program("#version 120\nuniform vec4 c; void main(){gl_FragColor=c;}",0);
    sprite=program("#version 120\nuniform sampler2D s;varying vec2 tc;void main(){gl_FragColor=texture2D(s,tc);}",1);
    rgb=glGetUniformLocation(flat,"c");
    rgba=glGetUniformLocation(over,"c");
    assert(rgb>=0 && rgba>=0);
    GLubyte pix[32][32][4];
    for(int i=0;i<32;i++)for(int j=0;j<32;j++){
        int r=(i-16)*(i-16)+(j-16)*(j-16);
        pix[i][j][0]=210;
        pix[i][j][1]=32+6*i;
        pix[i][j][2]=40+6*j;
        pix[i][j][3]=r<64?255:r<196?144:0;
    }
    GLuint tex;
    glGenTextures(1,&tex);
    glBindTexture(GL_TEXTURE_2D,tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,32,32,0,GL_RGBA,GL_UNSIGNED_BYTE,pix);
    glViewport(0,0,W,H);
    glDisable(GL_DITHER);
    glEnableClientState(GL_VERTEX_ARRAY);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(.08f,.13f,.22f,1);
    assert(!glGetError());
}
static void rect(int x,int y,int w,int h)
{
    float a=2.f*x/W-1, b=2.f*y/H-1, c=2.f*(x+w)/W-1, d=2.f*(y+h)/H-1;
    float v[]={a,b, c,b, c,d, a,b, c,d, a,d};
    glVertexPointer(2,GL_FLOAT,0,v);
    glDrawArrays(GL_TRIANGLES,0,6);
}
static void paint(int f)
{
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    if(canvas){
        glUseProgram(flat);
        for(int i=0;i<96;i++){
            glUniform3f(rgb,((f+i*13)&255)/255.f, (.5f+i%12)/12, (.5f+i/12)/8);
            rect((i%12)*133+2,(i/12)*96+1,130,94);
        }
    }
    glEnable(GL_BLEND);
    if(cards){
        glUseProgram(over);
        for(int i=0;i<24;i++){
            glUniform4f(rgba,(i%7+1)/8.f,((f*3+i*19)&255)/255.f,.72f,.375f);
            rect((f+173*i)%1120,(i*47)%480,480,288);
        }
    }
    if(icons){
        static const float uv[]={0,0,1,0,1,1,0,0,1,1,0,1};
        glUseProgram(sprite);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2,GL_FLOAT,0,uv);
        for(int i=0;i<128;i++)
            rect((i*191+2*f)%(W-64),(i*73+f)%(H-64),64,64);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    }
}
static uint32_t readback(int f)
{
    static unsigned char pixels[H*W*4];
    paint(f);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    uint32_t h=2166136261u;
    int changed=0;
    for(size_t i=0;i<sizeof(pixels);i++){
        h=(h^pixels[i])*16777619u;
        changed+=pixels[i]!=pixels[i%4];
    }
    assert(changed>100000 && !glGetError());
    return h;
}
int main(int argc,char **argv)
{
    assert(argc==8 && !strcmp(argv[1],"window") && atoi(argv[2])==W && atoi(argv[3])==H);
    int all=!strcmp(argv[4],"mixed");
    canvas=all||!strcmp(argv[4],"tiles");
    cards=all||!strcmp(argv[4],"cards");
    icons=all||!strcmp(argv[4],"icons");
    assert(canvas||cards||icons);
    int ms=atoi(argv[6]);
    assert(ms>=1000 && ms<=5000);
    setup();
    uint32_t first=readback(27);
    for(int i=0;i<12;i++){paint(i); glXSwapBuffers(display,win);}
    glFinish();
    int n=0;
    int64_t t0=now();
    do{
        paint(n++);
        glXSwapBuffers(display,win);
    }while(now()-t0<(int64_t)ms*1000000);
    glFinish();
    int64_t t1=now();
    uint32_t last=readback(133);
    assert(first!=last);
    printf("{\"t0\":%lld,\"t1\":%lld,\"frames\":%d,\"ms\":%.7f,\"first\":%u,\"last\":%u,\"renderer\":\"%s\"}\n",
           (long long)t0,(long long)t1,n,(t1-t0)/1e6/n,first,last,glGetString(GL_RENDERER));
    GLXContext context=glXGetCurrentContext();
    glXMakeCurrent(display,None,NULL);
    glXDestroyContext(display,context);
    XDestroyWindow(display,win);
    XCloseDisplay(display);
    return 0;
}
