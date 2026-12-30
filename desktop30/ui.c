/* SPDX-License-Identifier: MIT
 * GLX client on an XFCE desktop. Shader helpers adapted from ../field30/canvas.c. */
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

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <unistd.h>
#include <dlfcn.h>

enum { W = 960, H = 540 };
static Display *display;
static Window win;
static GLuint flat, over, sprite;
static GLint rgb, rgba;
static Window root;
static Atom pid_atom;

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
    int scr = DefaultScreen(display);
    assert(DisplayWidth(display,scr)==1600 && DisplayHeight(display,scr)==768);
    int opts[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    XVisualInfo *vi = glXChooseVisual(display, scr, opts);
    assert(vi && vi->depth==24);
    XSetWindowAttributes attr = {.colormap=XCreateColormap(display,root,vi->visual,AllocNone),
                                 .event_mask=StructureNotifyMask, .border_pixel=0};
    win = XCreateWindow(display,root,120,100,W,H,0,vi->depth,InputOutput,vi->visual,
                        CWColormap|CWBorderPixel|CWEventMask,&attr);
    XStoreName(display,win,"Poulsback - Desktop test");
    XWMHints wm = {.flags=InputHint,.input=False};
    XSetWMHints(display,win,&wm);
    unsigned long zero=0;
    XChangeProperty(display,win,XInternAtom(display,"_NET_WM_USER_TIME",False),
                    XA_CARDINAL,32,PropModeReplace,(unsigned char *)&zero,1);
    XMapWindow(display,win);
    XEvent e;
    do { XWindowEvent(display,win,StructureNotifyMask,&e); } while(e.type!=MapNotify);
    usleep(250000);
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
    /* Rasterize only the probe's own labels, once, into a monochrome atlas. */
    const char *labels[]={"Overview", "Display", "Network", "Downloads", "Preferences",
                          "Archive", "Local files", "Update complete", "All files are current"};
    Pixmap pm=XCreatePixmap(display,root,160,144,1);
    GC gc=XCreateGC(display,pm,0,NULL);
    XSetForeground(display,gc,0);
    XFillRectangle(display,pm,gc,0,0,160,144);
    XSetForeground(display,gc,1);
    XFontStruct *font=XLoadQueryFont(display,"fixed");
    assert(font);
    XSetFont(display,gc,font->fid);
    for(int i=0;i<9;i++) XDrawString(display,pm,gc,0,16*i+12,labels[i],strlen(labels[i]));
    XImage *im=XGetImage(display,pm,0,0,160,144,1,ZPixmap);
    assert(im);
    uint32_t pix[144][160];
    for(int y=0;y<144;y++)for(int x=0;x<160;x++)
        pix[y][x]=XGetPixel(im,x,y)?0xfff7f3ef:0;
    XDestroyImage(im);
    XFreePixmap(display,pm);
    XFreeGC(display,gc);
    XFreeFont(display,font);
    GLuint tex;
    glGenTextures(1,&tex);
    glBindTexture(GL_TEXTURE_2D,tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,160,144,0,GL_RGBA,GL_UNSIGNED_BYTE,pix);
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
static void label(int x,int y,int i)
{
    float a=i/9.f, b=(i+1)/9.f;
    float uv[]={0,b,1,b,1,a,0,b,1,a,0,a};
    glTexCoordPointer(2,GL_FLOAT,0,uv);
    rect(x,y,160,16);
}
static int wave(int f){return abs(f%96-48);}
static void paint(int f,int toast)
{
    int s=wave(f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    glUseProgram(flat);
    glUniform3f(rgb,.12f,.18f,.24f);
    rect(0,0,190,H);
    glUniform3f(rgb,.14f,.25f,.37f);
    rect(0,H-54,W,54);
    glUniform3f(rgb,.14f,.44f,.61f);
    rect(6,425,178,42);
    int y=427-s;
    for(int i=0;i<11;i++){
        int t=y-46*i;
        glUniform3f(rgb,.12f,.2f,.29f);
        rect(206,t,728,44);
        glUniform3f(rgb,.2f,.3f,.4f);
        rect(415,t+20,390,6);
        glUniform3f(rgb,.25f,.72f,.6f);
        rect(415,t+20,(i*87+3*f)%390,6);
        rect(222,t+14,16,16);
    }
    glUniform3f(rgb,.33f,.45f,.56f);
    rect(948,350-5*s,6,86);
    glEnable(GL_BLEND);
    glUseProgram(over);
    glUniform4f(rgba,.35f,.56f,.96f,.19f);
    rect(206,y-46*((f/8)%7),728,44);
    glUniform4f(rgba,.01f,.02f,.03f,.18f);
    rect(190,0,6,H-54);
    rect(0,H-60,W,6);
    glUseProgram(sprite);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    label(25,H-34,0);
    for(int i=0;i<6;i++)label(24,438-46*i,i+1);
    for(int i=0;i<11;i++)label(260,y-46*i+14,i%6+1);
    if(toast){
        int x=938-7*s;
        glUseProgram(over);
        glUniform4f(rgba,.01f,.04f,.07f,.3f);
        rect(x-6,342,342,110);
        glUniform4f(rgba,.13f,.28f,.38f,.94f);
        rect(x,350,330,98);
        glUniform4f(rgba,.3f,.84f,.65f,.88f);
        rect(x,350,6,98);
        glUseProgram(sprite);
        label(x+26,408,7);
        label(x+26,378,8);
    }
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
}
static uint32_t fingerprint(int f)
{
    static unsigned char pixels[H*W*4];
    paint(f,1);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    uint32_t h=2166136261u;
    for(size_t i=0;i<sizeof(pixels);i++)h=(h^pixels[i])*16777619u;
    assert(!glGetError());
    return h;
}
static void swap(void)
{
    glXSwapBuffers(display,win);
    XSync(display,False);
}
static void position(int *x,int *y)
{
    Window child;
    assert(XTranslateCoordinates(display,win,root,0,0,x,y,&child));
}
static void move(int f)
{
    int x,y,xx,yy;
    position(&x,&y);
    XMoveWindow(display,win,104+8*wave(f),72+2*wave(f));
    int64_t end=now()+1000000000;
    do {
        XEvent e;
        XWindowEvent(display,win,StructureNotifyMask,&e);
        position(&xx,&yy);
        assert(now()<end);
    } while(xx==x && yy==y);
    assert(xx>=0 && xx+W<=1600 && yy>=0 && yy+H<=768);
}
static void series(const char *name,int drag,int redraw,int toast,int n)
{
    int us[512], draw[512];
    paint(0,0);
    glFinish();
    swap();
    usleep(120000);
    XSync(display,True);
    for(int i=-24;i<n;i++){
        int f=i+96;
        int64_t start=now();
        if(drag)move(f);
        if(redraw){
            int64_t submit=now();
            paint(f,toast);
            glFinish();
            if(i>=0)draw[i]=(now()-submit)/1000;
            swap();
        }
        if(i>=0)us[i]=(now()-start)/1000;
    }
    assert(!glGetError());
    printf(",\"%s\":[",name);
    for(int i=0;i<n;i++)printf("%s%d",i?",":"",us[i]);
    printf("]");
    if(redraw){
        printf(",\"%s_gl\":[",name);
        for(int i=0;i<n;i++)printf("%s%d",i?",":"",draw[i]);
        printf("]");
    }
    fflush(stdout);
}
static int owns(Window w,unsigned long pid)
{
    Atom type;
    int fmt;
    unsigned long count,more;
    unsigned char *data=NULL;
    int rc=XGetWindowProperty(display,w,pid_atom,0,1,False,XA_CARDINAL,
                              &type,&fmt,&count,&more,&data);
    int ok=rc==Success && fmt==32 && count==1 && data && *(unsigned long *)data==pid;
    if(data)XFree(data);
    return ok;
}
static void notifications(int pid,int n)
{
    void *lib=dlopen("libnotify.so.4",RTLD_NOW);
    assert(lib);
    int (*init)(const char*)=dlsym(lib,"notify_init");
    void *(*create)(const char*,const char*,const char*)=dlsym(lib,"notify_notification_new");
    void (*expire)(void*,int)=dlsym(lib,"notify_notification_set_timeout");
    int (*show)(void*,void*)=dlsym(lib,"notify_notification_show");
    int (*hide)(void*,void*)=dlsym(lib,"notify_notification_close");
    void (*unref)(void*)=dlsym(lib,"g_object_unref");
    assert(init && create && expire && show && hide && unref && init("Poulsback test"));
    XSelectInput(display,root,SubstructureNotifyMask);
    printf("{\"notify\":[");
    for(int i=-2;i<n;i++){
        void *msg=create("Update complete","All files are current",NULL);
        assert(msg);
        expire(msg,5000);
        XSync(display,True);
        int64_t begin=now();
        assert(show(msg,NULL));
        Window w=None;
        XEvent e;
        while(!w){
            XWindowEvent(display,root,SubstructureNotifyMask,&e);
            if(e.type==MapNotify && owns(e.xmap.window,pid))w=e.xmap.window;
        }
        if(i>=0)printf("%s%ld",i?",":"",(long)((now()-begin)/1000));
        fflush(stdout);
        usleep(170000);
        assert(hide(msg,NULL));
        do {XWindowEvent(display,root,SubstructureNotifyMask,&e);}
        while(e.type!=UnmapNotify || e.xunmap.window!=w);
        unref(msg);
        usleep(100000);
    }
    puts("]}");
}
int main(int argc,char **argv)
{
    assert(argc==3);
    int n=atoi(argv[2]);
    assert(n>0 && n<=512);
    display=XOpenDisplay(NULL);
    assert(display);
    root=DefaultRootWindow(display);
    pid_atom=XInternAtom(display,"_NET_WM_PID",False);
    if(!strcmp(argv[1],"gl")){
        setup();
        uint32_t a=fingerprint(2), b=fingerprint(37);
        assert(a!=b);
        printf("{\"fnv\":[%u,%u]",a,b);
        series("move",1,0,0,n);
        series("redraw",0,1,0,n);
        series("drag",1,1,0,n);
        series("toast",0,1,1,n);
        puts("}");
        glXMakeCurrent(display,None,NULL);
        XDestroyWindow(display,win);
    }else notifications(atoi(argv[1]),n);
    XCloseDisplay(display);
    return 0;
}
