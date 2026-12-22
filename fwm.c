#include <X11/X.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <signal.h>
#include <X11/extensions/Xinerama.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <stdlib.h>

// TODO
// ed capire come captare anche le combinazioni con numlock

Atom wmProtocols;
Atom wmDeleteWindow;

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MODMASK Mod1Mask
#define MAXENTRY 30

enum modes
{
    TILE,
    MONOCLE
};

enum modes mode = TILE;

unsigned int pad = 10, hpad = 30;

// stack fact
double sfact = 0.5;

Display * dpy;

struct client
{
    Window win;
    struct monit *actualMon;
};

struct client clients[MAXENTRY];
unsigned int clientLen;

struct monit
{
    unsigned int id;
    int x, y;
    unsigned int w, h;
};

struct monit mon[MAXENTRY];
struct monit *selmon;
unsigned int monLen;

struct args
{
    struct monit m;
    char **av;
    int step;
};

struct keyb
{
    unsigned int keycode;
    unsigned int mask;
    void (*task)(struct args *arg);
    struct args arg;
};

static Window topLevelOf(Window w) 
{
    Window root = DefaultRootWindow(dpy);
    Window rootR = None;

    if (w == None || w == PointerRoot || w == root) return None;

    Window parent = None;
    Window *children = NULL;
    unsigned int nchildren = 0;

    while (w != root && XQueryTree(dpy, w, &rootR, &parent, &children, &nchildren) != 0) 
    {
        if (children) 
        {
            XFree(children);
            children = NULL;
        }
        if (parent == root || parent == None) return w;
        w = parent;
    }

    return None;
}

Window getFocusedWindow() 
{
    Window focusWin = None;
    int revert_to = 0;
    XGetInputFocus(dpy, &focusWin, &revert_to);

    Window root = DefaultRootWindow(dpy);

    if (focusWin == None || focusWin == PointerRoot) return None;
    if (focusWin == root) return root;

    return topLevelOf(focusWin);
}

static bool winInMon(Window win, struct monit mon)
{
    Window root; 

    if (win == None || win == PointerRoot) return false;

    int x, y;
    unsigned int w, h, border_width = 0, depth = 0;
    
    if (!XGetGeometry(dpy, win, &root, &x, &y, &w, &h, &border_width, &depth)) return false;

    int tempx = x + (int)(w / 2);
    int tempy = y + (int)(h / 2);

    return (tempx >= mon.x && tempx < mon.x + (int)mon.w && tempy >= mon.y && tempy < mon.y + (int)mon.h);
}

static void updateSelmon(void)
{
    Window f = getFocusedWindow();
    for (unsigned int i = 0; i < clientLen; i++)
    {
        if (clients[i].win == f) 
        { 
            selmon = clients[i].actualMon; 
            return; 
        }
    }
}

static void getMonitor(struct monit list[], unsigned int *listLen)
{
    int event_base, error_base;
    if(XineramaQueryExtension(dpy, &event_base, &error_base) && XineramaIsActive(dpy)) 
    {
        int count = 0;
        XineramaScreenInfo *screens = XineramaQueryScreens(dpy, &count);
        if(screens) 
        {
            for(int i = 0; i < ((count > MAXENTRY) ? MAXENTRY : count); i++) 
            {
                list[i].id = screens[i].screen_number;
                list[i].w = screens[i].width;
                list[i].h = screens[i].height;
                list[i].x = screens[i].x_org;
                list[i].y = screens[i].y_org;
            }
            *listLen = (count > MAXENTRY) ? MAXENTRY : count;
            XFree(screens);
        }
    }
}

static int handleXError(Display *d, XErrorEvent *e) {
    if (e->error_code == BadWindow) return 0;
    char buf[128];
    XGetErrorText(d, e->error_code, buf, sizeof(buf));
    fprintf(stderr, "X error: %s (req %d, res 0x%lx)\n",
            buf, e->request_code, e->resourceid);
    return 0;
}

static void defrag(struct client cls[MAXENTRY], unsigned int *clsLen)
{
    if (clsLen == NULL) return;

    unsigned int limit = (*clsLen < MAXENTRY) ? *clsLen : MAXENTRY;
    unsigned int writeIdx = 0;

    for (unsigned int i = 0; i < limit; i++) 
    {
        if (cls[i].win != None) cls[writeIdx++] = cls[i];
    }

    for (unsigned int i = writeIdx; i < MAXENTRY; i++) cls[i].win = None;

    *clsLen = writeIdx;
}

static void clientInMon(struct client locclient[MAXENTRY], unsigned int *locclientLen, struct monit *mon)
{
    *locclientLen = 0;

    //printf("\n\n");
    for(unsigned int i = 0; i < clientLen; i++)
    {
        //printf("clients[i].actualMon(%p)\n", clients[i].actualMon);
        //printf("&mon(%p)\n", mon);
        if(clients[i].actualMon == mon)
        {
            locclient[(*locclientLen)++] = clients[i];
        }
    }
    //printf("\n\n");

    defrag(locclient, locclientLen);
}

static void insertClient(struct client locclient[MAXENTRY], unsigned int *locclientLen, Window win)
{
    if (!locclient || !locclientLen) return;
    if (*locclientLen >= MAXENTRY) return;
    if (win == None || win == DefaultRootWindow(dpy)) return;

    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, win, &wa)) return;

    if(wa.override_redirect || wa.class != InputOutput || wa.map_state != IsViewable) return;

    for(unsigned int i = 0; i < *locclientLen; i++)
    {
        if (locclient[i].win == win) return;
    }

    for(unsigned int i = *locclientLen; i > 0; i--)
    {
        locclient[i] = locclient[i - 1];
    }

    locclient[0].win = win;
    (*locclientLen)++;
}

static void removeClient(struct client locclient[MAXENTRY], unsigned int *locclientLen, Window win)
{
    bool removed = false;
    for(unsigned int i = 0; i < *locclientLen; i++)
    {
        if(locclient[i].win == win)
        {
            locclient[i].win = None;
            removed = true;
        }
    }

    if(removed) defrag(locclient, locclientLen);
}

static void monocleInMon(struct monit *mon)
{
    if(monLen == 0) return;

    struct client locclient[MAXENTRY];
    unsigned int locclientLen = 0;
    Window subwin = getFocusedWindow();

    bool fallback = true;

    for(unsigned int i = 0; i < clientLen; i++)
    {
        if(clients[i].win == subwin && clients[i].actualMon == mon)
        {
            fallback = false;
            break;
        }
    }

    if(fallback)
    {
        clientInMon(locclient, &locclientLen, mon);
        if(locclientLen == 0) return;
        subwin = locclient[0].win;
    }

    if(subwin == None || subwin == DefaultRootWindow(dpy)) return;

    XMoveResizeWindow(dpy, subwin, mon->x + pad / 2, mon->y + hpad / 2, mon->w - pad, mon->h - hpad);
    XRaiseWindow(dpy, subwin);
}

void monocle(struct args *arg)
{
    updateSelmon();
    mode = MONOCLE;
    monocleInMon(selmon);
}

static void tileInMon(struct monit *mon)
{
    if (monLen == 0) return;

    unsigned int w, h;

    struct client locclient[MAXENTRY];
    unsigned int locclientLen = 0;

    clientInMon(locclient, &locclientLen, mon);

    //printf("\nmon a cui faccio tile(%p)\n", mon);
    //printf("finestre che ne fanno parte(%d)\n", locclientLen);

    //printf("\n\ndentro tile\n");
    //printf("numero di client(%d)\n", locclientLen);

    if(locclientLen == 1) 
    {
        monocleInMon(mon);
        mode = TILE;
        return;
    }

    w = mon->w;
    h = mon->h;

    // area let to the rightest window
    // that i handle as the "master"
    // so the area that he cover is the actual monitor area
    // less the stack one
    //
    // the stack is to the left, where the new window append;
    // the right is where the oldest live

    int masterArea = w - (sfact * w);

    if(locclientLen == 0 || (((int)w - masterArea) / ((int)locclientLen - 1)) < 1) return;

    int widthclient = ((int)w - masterArea) / ((int)locclientLen - 1) - (int)pad;
    if (widthclient < 1) widthclient = 1;

    for(unsigned int i = 0; i < locclientLen - 1; i++)
    {
        if(locclient[i].win == None) continue;

        //printf("%d\n", pad / 2 + i);
        //printf("%d\n", hpad / 2);
        //printf("%d\n", w / clientLen - pad);
        //printf("%d\n", h - hpad);

        XMoveResizeWindow(dpy, locclient[i].win,
                mon->x + pad / 2 + ((widthclient + pad) * i),
                mon->y + hpad / 2,
                widthclient,
                h - hpad
        );

    }

    if(locclient[locclientLen - 1].win == None) return;

    XMoveResizeWindow(dpy, locclient[locclientLen - 1].win,
            mon->x + pad / 2 + ((int)w - (int)masterArea),
            mon->y + hpad / 2,
            ((int)w - ((int)w - masterArea)) - (int)pad,
            h - hpad
            );

}

void tile(struct args *arg) 
{
    updateSelmon();
    mode = TILE;
    tileInMon(selmon);
}

void resize(struct args *arg)
{
    double nextOne = sfact + ((double)arg->step / 10);

    if(mode == TILE && nextOne < 0.8 && nextOne > 0.2) 
    {
        sfact = nextOne;
        tile(NULL);
    }
}


static void scan(struct client cls[MAXENTRY], unsigned int *clsLen)
{
    Window root = DefaultRootWindow(dpy);
    Window root_return, parent_return, *wins = NULL;

    unsigned int n = 0;
    unsigned int len = 0;

    XQueryTree(dpy, root, &root_return, &parent_return, &wins, &n);

    for(unsigned int i = 0; i < n && len < MAXENTRY; i++) 
    {
        XWindowAttributes a;
        if(XGetWindowAttributes(dpy, wins[i], &a) &&
                !a.override_redirect && a.class == InputOutput &&
                a.map_state == IsViewable
          )
        {
            for(unsigned int j = 0; j < monLen; j++)
            {
                if(winInMon(wins[i], mon[j]))
                {
                    cls[len].actualMon = &mon[j];
                }
            }
            cls[len++].win = wins[i];
        }
    }

    *clsLen = len;
    if (wins) XFree(wins);
}


static bool supportDelete(Display *dpy, Window win, Atom wmDeleteWindow) 
{
    Atom *protocols = NULL;
    int count = 0;
    bool supported = false;

    if(XGetWMProtocols(dpy, win, &protocols, &count) && protocols != NULL) 
    {
        for(int i = 0; i < count; i++) 
        {
            if(protocols[i] == wmDeleteWindow) 
            {
                supported = true;
                break;
            }
        }
        XFree(protocols);
    }

    return supported;
}

void moveFocus(struct args *arg)
{
    updateSelmon();

    struct client locclient[MAXENTRY];
    unsigned int locclientLen;
    clientInMon(locclient, &locclientLen, selmon);

    if (locclientLen == 0) return;

    Window focusWin = getFocusedWindow();
    int idxCurrClient = 0;

    for(unsigned int i = 0; i < locclientLen; i++)
    {
        if(locclient[i].win == focusWin) 
        {
            idxCurrClient = i;
            break;
        }
    }

    int n = (int)locclientLen;
    idxCurrClient = (idxCurrClient + arg->step + n) % n;

    //printf("\n\nselmon->idxCurrClient %d\n\n", selmon->idxCurrClient);

    XSetInputFocus(dpy, locclient[idxCurrClient].win, RevertToPointerRoot, CurrentTime);

    if(mode == MONOCLE) monocle(NULL);

}

void moveClient(struct args *arg)
{
    updateSelmon();

    struct client locclient[MAXENTRY];
    unsigned int locclientLen;
    clientInMon(locclient, &locclientLen, selmon);

    if (locclientLen == 0) return;

    //printf("changing\n");
    //for(int i = 0; i < locclientLen; i++) printf("locclient[i](%d)\n", (int)locclient[i]);
    //printf("\n");

    Window focusWin = getFocusedWindow();
    int idxCurrClient = 0;

    for(unsigned int i = 0; i < locclientLen; i++)
    {
        if(locclient[i].win == focusWin) 
        {
            idxCurrClient = i;
            break;
        }
    }

    int oldidx = idxCurrClient;

    int n = (int)locclientLen;
    int newidx = (idxCurrClient + arg->step + n) % n;

    for(unsigned int i = 0; i < clientLen; i++)
    {
        if(clients[i].win == locclient[newidx].win)
        {
            clients[i].win = locclient[oldidx].win;

        }else if(clients[i].win == locclient[oldidx].win)
        {
            clients[i].win = locclient[newidx].win;
        }
    }

    if(mode == TILE) tile(NULL);
}

void closeWin(struct args *arg)
{
    updateSelmon();

    //printf("\nprima di rompere selmon->idxCurrClient(%d)\n", selmon->idxCurrClient);

    Window subwin = getFocusedWindow();
    if (subwin == None || subwin == DefaultRootWindow(dpy)) return;

    if (supportDelete(dpy, subwin, wmDeleteWindow))
    {
        XEvent msg = {0};
        msg.xclient.type = ClientMessage;
        msg.xclient.window = subwin;
        msg.xclient.message_type = wmProtocols;
        msg.xclient.format = 32;
        msg.xclient.data.l[0] = (long)wmDeleteWindow;
        msg.xclient.data.l[1] = CurrentTime;

        XSendEvent(dpy, subwin, False, NoEventMask, &msg);
    }
    else
    {
        XDestroyWindow(dpy, subwin);
    }

    XFlush(dpy);
}

void spawn(struct args *arg)
{
    if (!arg || !arg->av || !arg->av[0])
        return;

    pid_t pid = fork();
    if (pid < 0) 
    {
        perror("fork");
        return;
    }

    if (pid == 0) 
    {
        // restore the correct signal for the
        // executed app
        
        signal(SIGCHLD, SIG_DFL);
        if (dpy)
            close(ConnectionNumber(dpy));
        setsid();
        execvp(arg->av[0], arg->av);
        perror("execvp");
        _exit(127);
    }
}

static bool isClient(Window w)
{
    //printf("\nisclient\n");
    for (unsigned int i = 0; i < clientLen; i++)
    {
        //printf("loop window(%d)\n", (int)client[i]);
        if (clients[i].win == w) return true;
    }
    //printf("\nisclient\n");
    return false;
}

static void arrange(void)
{
    for(unsigned int i = 0; i < monLen; i++)
    {
        if(mode == TILE) tileInMon(&mon[i]);
        else monocleInMon(&mon[i]);
    }
}

static void reassignFocus(struct monit *closedMon)
{
    if(isClient(getFocusedWindow()) || clientLen == 0) return;

    struct client next = clients[0];
    for(unsigned int i = 0; i < clientLen; i++)
    {
        if(clients[i].actualMon == closedMon) 
        { 
            next = clients[i]; 
            break; 
        }
    }

    selmon = next.actualMon;
    XSetInputFocus(dpy, next.win, RevertToPointerRoot, CurrentTime);
}

static void unmanageClients()
{
    for(unsigned int i = 0; i < clientLen; i++)
    {
        XUngrabButton(dpy, AnyButton, AnyModifier, clients[i].win);
        XUngrabKey(dpy, AnyKey, AnyModifier, clients[i].win);
    }
}

void quit(struct args *arg)
{
    if(!dpy) return;

    Window root = DefaultRootWindow(dpy);
    XSetErrorHandler(NULL);

    XUngrabKey(dpy, AnyKey, AnyModifier, root);
    XUngrabButton(dpy, AnyButton, AnyModifier, root);
    XSelectInput(dpy, root, NoEventMask);

    unmanageClients();

    XSync(dpy, False);
    XCloseDisplay(dpy);

    exit(0);
}

void manage(XEvent ev)
{

    XWindowAttributes wa;

    switch (ev.type) 
    {
        case MapRequest:
            // Filtra override_redirect (menu/tooltip non vanno gestiti come client)
            if (!XGetWindowAttributes(dpy, ev.xmaprequest.window, &wa) || wa.override_redirect) break;
            XMapWindow(dpy, ev.xmaprequest.window);
            break;
        case ConfigureRequest:
            {
                XConfigureRequestEvent *cr = &ev.xconfigurerequest;

                if (isClient(cr->window))
                {
                    XWindowAttributes a;
                    if (XGetWindowAttributes(dpy, cr->window, &a))
                    {
                        XConfigureEvent ce = 
                        {
                            .type = ConfigureNotify, .display = dpy,
                            .event = cr->window, .window = cr->window,
                            .x = a.x, .y = a.y, .width = a.width, .height = a.height,
                            .border_width = a.border_width,
                            .above = None, .override_redirect = False
                        };

                        XSendEvent(dpy, cr->window, False, StructureNotifyMask, (XEvent *)&ce);
                    }
                }
                else
                {
                    XWindowChanges wc = 
                    {
                        .x = cr->x, .y = cr->y,
                        .width = cr->width, .height = cr->height,
                        .border_width = cr->border_width,
                        .sibling = cr->above, .stack_mode = cr->detail
                    };
                    XConfigureWindow(dpy, cr->window, cr->value_mask, &wc);
                }
                break;
            }
        case MapNotify:
            {
                if (XGetWindowAttributes(dpy, ev.xmap.window, &wa) &&
                        !wa.override_redirect &&
                        wa.class == InputOutput &&
                        wa.map_state == IsViewable)
                {
                    updateSelmon();
                    insertClient(clients, &clientLen, ev.xmap.window);

                    for(unsigned int i = 0; i < clientLen; i++)
                    {
                        if(clients[i].win == ev.xmap.window)
                        {
                            clients[i].actualMon = selmon;
                            break;
                        }
                    }

                    XSetInputFocus(dpy, ev.xmap.window, RevertToPointerRoot, CurrentTime);

                    if (mode == TILE ) tileInMon(selmon);
                    else if (mode == MONOCLE) monocleInMon(selmon);

                }
            }
            break;

        case UnmapNotify:
        case DestroyNotify:
            {
                Window w = (ev.type == UnmapNotify) ? ev.xunmap.window : ev.xdestroywindow.window;

                if(!isClient(w)) break;
                struct monit *closedMon = NULL;
                for(unsigned int i = 0; i < clientLen; i++)
                {
                    if(clients[i].win == w) closedMon = clients[i].actualMon;
                }
                removeClient(clients, &clientLen, w);
                reassignFocus(closedMon);
                arrange();
                break;
            }
    }
}

void moveClientInMon(struct args *arg)
{
    updateSelmon();

    if(arg->step < (int)monLen && arg->step >= 0)
    {
        Window focusWin = getFocusedWindow();

        if(focusWin == None || focusWin == DefaultRootWindow(dpy)) return;

        for(unsigned int i = 0; i < clientLen; i++)
        {
            if(clients[i].win == focusWin)
            {
                clients[i].actualMon = &mon[arg->step];
            }
        }
        //XSetInputFocus(dpy, focusWin, RevertToPointerRoot, CurrentTime);

        if (mode == TILE)
        {
            tileInMon(selmon);
            tileInMon(&mon[arg->step]);
        }
        else if (mode == MONOCLE)
        {
            monocleInMon(selmon);
            monocleInMon(&mon[arg->step]);
        }
    }
}

int main(void)
{
    XEvent ev;

    if(!(dpy = XOpenDisplay(0x0))) return 1;

    wmProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    wmDeleteWindow = XInternAtom(dpy, "WM_DELETE_WINDOW", False);

    XSetErrorHandler(handleXError);
    XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureRedirectMask | SubstructureNotifyMask);
    //XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureNotifyMask);
    XSync(dpy, False);

    signal(SIGCHLD, SIG_IGN);

    struct keyb keybs[] = 
    {
        { XKeysymToKeycode(dpy, XStringToKeysym("q")), MODMASK|ShiftMask, closeWin,
            { .av = NULL } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("f")), MODMASK, monocle,
            { .av = NULL } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("t")), MODMASK, tile, 
            { .av = NULL } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("d")), MODMASK, spawn, 
            { .av = (char *[]){"dmenu_run", NULL} } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("Return")), MODMASK, spawn, 
            { .av = (char *[]){"xterm", NULL} } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("e")), MODMASK|ShiftMask, quit, 
            { .av = NULL } 
        },
        
        // resize decrement the stack area
        // giving more space to the master 
        
        { XKeysymToKeycode(dpy, XStringToKeysym("j")), MODMASK, resize, 
            { .av = NULL, .step = -1} 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("k")), MODMASK, resize, 
            { .av = NULL, .step = +1} 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK, moveFocus, 
            { .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK, moveFocus, 
            { .av = NULL, .step = +1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK|ShiftMask, moveClient, 
            { .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK|ShiftMask, moveClient, 
            { .av = NULL, .step = +1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK|ShiftMask|ControlMask, moveClientInMon, 
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK|ShiftMask|ControlMask, moveClientInMon, 
            { .av = NULL, .step = 1 } 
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

    getMonitor(mon, &monLen);
    scan(clients, &clientLen);

    if (monLen == 0) 
    {
        mon[0] = (struct monit)
            { 
                0, 0, 0,
                DisplayWidth(dpy, DefaultScreen(dpy)),
                DisplayHeight(dpy, DefaultScreen(dpy)) 
            };
        monLen = 1;
    }else if (monLen > 0) 
    {
        struct client locclient[MAXENTRY];
        unsigned int locclientLen = 0;
        clientInMon(locclient, &locclientLen, &mon[0]);
        if(locclientLen > 0)
        {
            XSetInputFocus(dpy, locclient[0].win, RevertToPointerRoot, CurrentTime);
        }
    }

    selmon = &mon[0];

    for(;;)
    {
        XNextEvent(dpy, &ev);

        manage(ev);

        if(ev.type == KeyPress)
        {
            // loop on declared keys
            for(int i = 0; i < kblen; i++)
            {
                if(ev.xkey.keycode == keybs[i].keycode && ev.xkey.state == keybs[i].mask)
                {
                    keybs[i].task(&keybs[i].arg);
                }
            }
        }
        else if(ev.type == ButtonPress)
        {
            if(ev.xbutton.subwindow != None)
            {
                XSetInputFocus(dpy, ev.xbutton.subwindow, RevertToPointerRoot, CurrentTime);
            }
        }

        //printf("\n\nclients\n");
        //for(unsigned int i = 0; i < clientLen; i++)
        //{
        //    printf("%p\n", clients[i].actualMon);
        //    printf("%d\n", clients[i].win);
        //    printf("\n");
        //}
        //printf("%d\n", clientLen);
        //
        //printf("\n\nmonitor\n");
        //for(unsigned int i = 0; i < monLen; i++)
        //{
        //    //printf("monitor con x(%d) y(%d), indice %d\n", mon[i].x, mon[i].y, i);
        //    printf("monitor con puntatore(%p), indice %d\n", &mon[i], i);
        //}
        //printf("%d\n", monLen);
        //printf("puntatore monitor attivo(%p)\n\n", selmon);
    }
}
