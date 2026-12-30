/* SPDX-License-Identifier: MIT
 * Same GLX window and UI as ui.c. Only the back buffer changes during timing. */
#define main ui_main
#include "ui.c"
#undef main

static void measure(const char *key,int toast,int n)
{
    int durations[512];
    for(int i=-24;i<n;i++){
        int64_t begin=now();
        paint(i+96,toast);
        glFinish();
        if(i>=0)durations[i]=(now()-begin)/1000;
    }
    assert(!glGetError());
    printf(",\"%s\":[",key);
    for(int i=0;i<n;i++)printf("%s%d",i?",":"",durations[i]);
    printf("]");
}
int main(int argc,char **argv)
{
    assert(argc==2);
    int n=atoi(argv[1]);
    assert(n>0 && n<=512);
    display=XOpenDisplay(NULL);
    assert(display);
    root=DefaultRootWindow(display);
    setup();
    uint32_t a=fingerprint(2), b=fingerprint(37);
    assert(a!=b);
    printf("{\"fnv\":[%u,%u]",a,b);
    swap();
    usleep(250000);
    measure("back",0,n);
    measure("back_toast",1,n);
    puts("}");
    glXMakeCurrent(display,None,NULL);
    XDestroyWindow(display,win);
    XCloseDisplay(display);
    return 0;
}
