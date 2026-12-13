#include <X11/X.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MODMASK Mod1Mask

unsigned int pad = 30, hpad = 30;

Display * dpy;

struct args
{
    Window win;
    char **av;
};

struct keyb
{
    unsigned int keycode;
    unsigned int mask;
    void (*task)(struct args *arg);
    struct args arg;
};

static bool supportDelete(Display *dpy, Window win, Atom wm_delete_window) 
{
    Atom *protocols = NULL;
    int count = 0;
    bool supported = false;

    if(XGetWMProtocols(dpy, win, &protocols, &count) && protocols != NULL) 
    {
        for(int i = 0; i < count; i++) 
        {
            if(protocols[i] == wm_delete_window) 
            {
                supported = true;
                break;
            }
        }
        XFree(protocols);
    }

    return supported;
}

void closeWin(struct args *arg)
{
    Window subwin = arg->win;
    if(subwin == None || subwin == DefaultRootWindow(dpy)) return;

    Atom wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);

    if(supportDelete(dpy, subwin, wm_delete_window))
    {
        XEvent msg = {0};
        msg.xclient.type = ClientMessage;
        msg.xclient.window = subwin;
        msg.xclient.message_type = wm_protocols;
        msg.xclient.format = 32;
        msg.xclient.data.l[0] = (long)wm_delete_window;
        msg.xclient.data.l[1] = CurrentTime;

        XSendEvent(dpy, subwin, False, NoEventMask, &msg);
    }else
    {
        XDestroyWindow(dpy, subwin);
    }

    XFlush(dpy);
}

void winFullSize(struct args *arg)
{
    Window subwin = arg->win;
    if(subwin == None || subwin == DefaultRootWindow(dpy)) return;

    unsigned int w, h;

    w = DisplayWidth(dpy, 0x0);
    h = DisplayHeight(dpy, 0x0);

    XMoveResizeWindow(dpy, subwin, pad / 2, hpad / 2, w - pad, h - hpad);
}

void spawn(struct args *arg)
{
    if (!arg || !arg->av || !arg->av[0])
        return;

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }

    if (pid == 0) {
        if (dpy)
            close(ConnectionNumber(dpy));
        setsid();
        execvp(arg->av[0], arg->av);
        perror("execvp");
        _exit(127);
    }
}

int main(void)
{
    XWindowAttributes attr;

    XButtonEvent start;
    XEvent ev;

    if(!(dpy = XOpenDisplay(0x0))) return 1;
    
    // kill the exited son
    signal(SIGCHLD, SIG_IGN);


    struct keyb keybs[] = 
    {
        { XKeysymToKeycode(dpy, XStringToKeysym("q")), MODMASK|ShiftMask, closeWin, { .win = None, .av = NULL } },
        { XKeysymToKeycode(dpy, XStringToKeysym("f")), MODMASK, winFullSize, { .win = None, .av = NULL } },
        { XKeysymToKeycode(dpy, XStringToKeysym("d")), MODMASK|ShiftMask, spawn, 
            { .win = None, .av = (char *[]){"dmenu_run", NULL} } 
        },
    };

    int kblen = sizeof(keybs) / sizeof(struct keyb);

    //declaring keys due of the keybs declare
    for(int i = 0; i < kblen; i++)
    {
        XGrabKey(dpy, keybs[i].keycode, keybs[i].mask, DefaultRootWindow(dpy), True, GrabModeAsync, GrabModeAsync);
    }

    XGrabButton(dpy, 1, MODMASK, DefaultRootWindow(dpy), True,
            ButtonPressMask|ButtonReleaseMask|PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None);

    XGrabButton(dpy, 3, MODMASK, DefaultRootWindow(dpy), True,
            ButtonPressMask|ButtonReleaseMask|PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None);

    start.subwindow = None;
    for(;;)
    {
        XNextEvent(dpy, &ev);

        if(ev.type == KeyPress)
        {
            // loop on declared keys
            unsigned int cleanState = ev.xkey.state & ~(Mod2Mask | LockMask);
            for(int i = 0; i < kblen; i++)
            {
                if(ev.xkey.keycode == keybs[i].keycode && cleanState == keybs[i].mask)
                {
                    keybs[i].arg.win = ev.xkey.subwindow;

                    keybs[i].task(&keybs[i].arg);
                }
            }
        }
        else if(ev.type == ButtonPress && ev.xbutton.subwindow != None)
        {
            // XEvent struct contains xbutton, that is a XButtonEvent struct

            if(ev.xbutton.button == 1)
            {
                XRaiseWindow(dpy, ev.xbutton.subwindow);
            }

            XGetWindowAttributes(dpy, ev.xbutton.subwindow, &attr);
            start = ev.xbutton;
        }
        else if(ev.type == MotionNotify && start.subwindow != None)
        {
            // difference against start cursor cordinate
            // calculate the new dimension, if we were pressing
            // button1 otherwise the new pose

            int xdiff = ev.xmotion.x_root - start.x_root;
            int ydiff = ev.xmotion.y_root - start.y_root;
            XMoveResizeWindow(dpy, start.subwindow,
                    attr.x + (start.button==1 ? xdiff : 0),
                    attr.y + (start.button==1 ? ydiff : 0),
                    MAX(1, attr.width + (start.button==3 ? xdiff : 0)),
                    MAX(1, attr.height + (start.button==3 ? ydiff : 0)));
        }
        else if(ev.type == ButtonRelease)
        {
            // if we stopped moving the subwindow
            // we set it to none to avoid
            // weird behavior

            start.subwindow = None;
        }
    }
}
