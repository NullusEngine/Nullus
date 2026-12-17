// Controlled GUI driver fixture. It has no Bridge, Editor service or MCP tools.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

static atomic_int running=1;
static int confirm_discard(void){
    int channel[2];if(pipe(channel)!=0)return 0;
    const pid_t parent=getpid(),child=fork();
    if(child==0){
        close(channel[0]);dup2(channel[1],STDOUT_FILENO);close(channel[1]);
        if(prctl(PR_SET_PDEATHSIG,SIGKILL)!=0||getppid()!=parent)_exit(2);
        execl("/usr/bin/zenity","zenity","--question","--switch","--extra-button=Cancel","--extra-button=No","--extra-button=Yes",
            "--title","Unsaved Scene Changes","--width=300","--height=0","--no-markup","--text",
            "The current scene has unsaved changes.\n\nDo you want to save them before continuing?","--icon-name=dialog-question",(char*)0);
        _exit(2);
    }
    close(channel[1]);char answer[32]={0};ssize_t length=child>0?read(channel[0],answer,sizeof(answer)-1):-1;close(channel[0]);
    if(child<0)return 0;int status=0;waitpid(child,&status,0);
    return length>0&&strncmp(answer,"No",2)==0&&WIFEXITED(status);
}
static void* worker(void*unused){
    (void)unused;unsigned tick=0;const struct timespec pause={0,100000000};
    while(atomic_load(&running)){fprintf(stderr,"controlled-ui-worker:%u\n",++tick);fflush(stderr);nanosleep(&pause,0);}return 0;
}
int main(void){
    setenv("NO_AT_BRIDGE","1",1);
    Display*d=XOpenDisplay(0);if(!d)return 2;
    Window root=DefaultRootWindow(d),window=XCreateSimpleWindow(d,root,0,0,1280,720,0,0,0x333333);
    Atom pid=XInternAtom(d,"_NET_WM_PID",False),name=XInternAtom(d,"_NET_WM_NAME",False),utf8=XInternAtom(d,"UTF8_STRING",False),protocol=XInternAtom(d,"WM_PROTOCOLS",False),ping=XInternAtom(d,"_NET_WM_PING",False),close=XInternAtom(d,"WM_DELETE_WINDOW",False);
    long process=getpid();XChangeProperty(d,window,pid,XA_CARDINAL,32,PropModeReplace,(unsigned char*)&process,1);
    const char title[]="ControlledUiProbe_NotEditor";XStoreName(d,window,title);XChangeProperty(d,window,name,utf8,8,PropModeReplace,(const unsigned char*)title,sizeof(title)-1);
    Atom protocols[]={ping,close};XSetWMProtocols(d,window,protocols,2);
    XSelectInput(d,window,ExposureMask|ButtonPressMask|ButtonReleaseMask|StructureNotifyMask);XMapWindow(d,window);XFlush(d);
    GC gc=XCreateGC(d,window,0,0);pthread_t thread;pthread_create(&thread,0,worker,0);int menu=0;
    while(atomic_load(&running)){
        XEvent event;XNextEvent(d,&event);
        if(event.type==ClientMessage&&event.xclient.message_type==protocol){
            if((Atom)event.xclient.data.l[0]==ping){event.xclient.window=root;XSendEvent(d,root,False,SubstructureNotifyMask|SubstructureRedirectMask,&event);XFlush(d);}
            else if((Atom)event.xclient.data.l[0]==close){
                if(getenv("NULLUS_UI_PROBE_SAVE_DIALOG")){
                    XUnmapWindow(d,window);XFlush(d);
                    if(!confirm_discard()){atomic_store(&running,0);return 3;}
                }
                atomic_store(&running,0);
            }
        }
        if(event.type==ButtonPress){menu=event.xbutton.x<60&&event.xbutton.y<32?!menu:0;}
        if(event.type==Expose||event.type==ButtonPress){
            XSetForeground(d,gc,0x333333);XFillRectangle(d,window,gc,0,0,1280,720);
            if(menu){XSetForeground(d,gc,0xaabbcc);XFillRectangle(d,window,gc,8,36,290,120);}XFlush(d);
        }
    }
    pthread_join(thread,0);XFreeGC(d,gc);XDestroyWindow(d,window);XCloseDisplay(d);return 0;
}
