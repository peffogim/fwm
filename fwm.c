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

Atom wmprotocols;
Atom wmdeletewindow;

#define MAX(a, b) ((a) > (b) ? (a) : (b))
// #define MODMASK Mod1Mask
#define MODMASK Mod4Mask
#define MAXENTRY 30
#define MAXWS 9

enum modes
{
    TILE,
    MONOCLE
};

enum modes mode = TILE;
int actualws = 0;

unsigned int pad = 200, hpad = 180, innerpad = 20;

// stack fact
double sfact = 0.5;

Display * dpy;

struct client
{
    Window win;
    int ws;
    struct monit *actualmon;
};

struct client clients[MAXENTRY];
unsigned int clientlen;

struct monit
{
    unsigned int id;
    int x, y;
    unsigned int w, h;
};

struct monit mon[MAXENTRY];
struct monit *selmon;
unsigned int monlen;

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

static Window toplevelof(Window w) 
{
    Window root = DefaultRootWindow(dpy);
    Window rootr = None;

    if (w == None || w == PointerRoot || w == root) return None;

    Window parent = None;
    Window *children = NULL;
    unsigned int nchildren = 0;

    while (w != root && XQueryTree(dpy, w, &rootr, &parent, &children, &nchildren) != 0) 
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

Window getfocusedwindow() 
{
    Window focuswin = None;
    int revert_to = 0;
    XGetInputFocus(dpy, &focuswin, &revert_to);

    Window root = DefaultRootWindow(dpy);

    if (focuswin == None || focuswin == PointerRoot) return None;
    if (focuswin == root) return root;

    return toplevelof(focuswin);
}

static bool wininmon(Window win, struct monit mon)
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

static void updateselmon(void)
{
    Window f = getfocusedwindow();
    for (unsigned int i = 0; i < clientlen; i++)
    {
        if (clients[i].win == f) 
        { 
            selmon = clients[i].actualmon; 
            return; 
        }
    }
}

static void getmonitor(struct monit list[], unsigned int *listlen)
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
            *listlen = (count > MAXENTRY) ? MAXENTRY : count;
            XFree(screens);
        }
    }
}

static int handlexerror(Display *d, XErrorEvent *e) {
    if (e->error_code == BadWindow) return 0;
    char buf[128];
    XGetErrorText(d, e->error_code, buf, sizeof(buf));
    fprintf(stderr, "X error: %s (req %d, res 0x%lx)\n",
            buf, e->request_code, e->resourceid);
    return 0;
}

static void defrag(struct client cls[MAXENTRY], unsigned int *clslen)
{
    if (clslen == NULL) return;

    unsigned int limit = (*clslen < MAXENTRY) ? *clslen : MAXENTRY;
    unsigned int writeidx = 0;

    for (unsigned int i = 0; i < limit; i++) 
    {
        if (cls[i].win != None) cls[writeidx++] = cls[i];
    }

    for (unsigned int i = writeidx; i < MAXENTRY; i++) cls[i].win = None;

    *clslen = writeidx;
}

static void clientinmon(struct client locclient[MAXENTRY], unsigned int *locclientlen, struct monit *mon)
{
    *locclientlen = 0;

    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].actualmon == mon && clients[i].ws == actualws)
        {
            locclient[(*locclientlen)++] = clients[i];
        }
    }

    defrag(locclient, locclientlen);
}

static void insertclient(struct client locclient[MAXENTRY], unsigned int *locclientlen, Window win)
{
    if (!locclient || !locclientlen) return;
    if (*locclientlen >= MAXENTRY) return;
    if (win == None || win == DefaultRootWindow(dpy)) return;

    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, win, &wa)) return;

    if(wa.override_redirect || wa.class != InputOutput || wa.map_state != IsViewable) return;

    for(unsigned int i = 0; i < *locclientlen; i++)
    {
        if (locclient[i].win == win) return;
    }

    for(unsigned int i = *locclientlen; i > 0; i--)
    {
        locclient[i] = locclient[i - 1];
    }

    locclient[0].win = win;
    locclient[0].ws = actualws;
    (*locclientlen)++;
}

static void removeclient(struct client locclient[MAXENTRY], unsigned int *locclientlen, Window win)
{
    bool removed = false;
    for(unsigned int i = 0; i < *locclientlen; i++)
    {
        if(locclient[i].win == win)
        {
            locclient[i].win = None;
            removed = true;
        }
    }

    if(removed) defrag(locclient, locclientlen);
}

static void monocleinmon(struct monit *mon)
{
    if(monlen == 0) return;

    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;

    clientinmon(locclient, &locclientlen, mon);
    if(locclientlen == 0) return;

    Window focus = getfocusedwindow();
    Window subwin = locclient[0].win;

    // tutte le finestre prendono la stessa area, cosi' nessuna
    // resta fuori schermo dopo un cambio di ws
    for(unsigned int i = 0; i < locclientlen; i++)
    {
        if(locclient[i].win == focus) subwin = focus;
        XMoveResizeWindow(dpy, locclient[i].win, mon->x + pad / 2, mon->y + hpad / 2, mon->w - pad, mon->h - hpad);
    }

    XRaiseWindow(dpy, subwin);
}

void monocle(struct args *arg)
{
    updateselmon();
    mode = MONOCLE;
    monocleinmon(selmon);
}

static void tileinmon(struct monit *mon)
{
    if (monlen == 0) return;

    unsigned int w, h;

    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;

    clientinmon(locclient, &locclientlen, mon);

    if(locclientlen == 1) 
    {
        monocleinmon(mon);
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

    int masterarea = w - (sfact * w);

    if(locclientlen == 0 || (((int)w - masterarea) / ((int)locclientlen - 1)) < 1) return;

    int widthclient = ((int)w - masterarea) / ((int)locclientlen - 1) - (int)innerpad;
    if (widthclient < 1) widthclient = 1;

    for(unsigned int i = 0; i < locclientlen - 1; i++)
    {
        if(locclient[i].win == None) continue;

        XMoveResizeWindow(dpy, locclient[i].win,
                mon->x + pad / 2 + ((widthclient + innerpad) * i),
                mon->y + hpad / 2,
                widthclient,
                h - hpad
        );

    }

    if(locclient[locclientlen - 1].win == None) return;

    XMoveResizeWindow(dpy, locclient[locclientlen - 1].win,
            mon->x + pad / 2 + ((int)w - (int)masterarea),
            mon->y + hpad / 2,
            ((int)w - ((int)w - masterarea)) - (int)pad,
            h - hpad
            );

}

void tile(struct args *arg) 
{
    updateselmon();
    mode = TILE;
    tileinmon(selmon);
}

void resize(struct args *arg)
{
    double nextone = sfact + ((double)arg->step / 10);

    if(mode == TILE && nextone < 0.8 && nextone > 0.2) 
    {
        sfact = nextone;
        tile(NULL);
    }
}


static void scan(struct client cls[MAXENTRY], unsigned int *clslen)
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
            // default: se il centro non cade in nessun monitor
            cls[len].actualmon = &mon[0];
            cls[len].ws = actualws;

            for(unsigned int j = 0; j < monlen; j++)
            {
                if(wininmon(wins[i], mon[j]))
                {
                    cls[len].actualmon = &mon[j];
                }
            }
            cls[len++].win = wins[i];
        }
    }

    *clslen = len;
    if (wins) XFree(wins);
}


static bool supportdelete(Display *dpy, Window win, Atom wmdeletewindow) 
{
    Atom *protocols = NULL;
    int count = 0;
    bool supported = false;

    if(XGetWMProtocols(dpy, win, &protocols, &count) && protocols != NULL) 
    {
        for(int i = 0; i < count; i++) 
        {
            if(protocols[i] == wmdeletewindow) 
            {
                supported = true;
                break;
            }
        }
        XFree(protocols);
    }

    return supported;
}

void movefocus(struct args *arg)
{
    updateselmon();

    struct client locclient[MAXENTRY];
    unsigned int locclientlen;
    clientinmon(locclient, &locclientlen, selmon);

    if (locclientlen == 0) return;

    Window focuswin = getfocusedwindow();
    int idxcurrclient = 0;

    for(unsigned int i = 0; i < locclientlen; i++)
    {
        if(locclient[i].win == focuswin) 
        {
            idxcurrclient = i;
            break;
        }
    }

    int n = (int)locclientlen;
    idxcurrclient = (idxcurrclient + arg->step + n) % n;

    XSetInputFocus(dpy, locclient[idxcurrclient].win, RevertToPointerRoot, CurrentTime);

    if(mode == MONOCLE) monocle(NULL);

}

void moveclient(struct args *arg)
{
    updateselmon();

    struct client locclient[MAXENTRY];
    unsigned int locclientlen;
    clientinmon(locclient, &locclientlen, selmon);

    if (locclientlen == 0) return;

    Window focuswin = getfocusedwindow();
    int idxcurrclient = 0;

    for(unsigned int i = 0; i < locclientlen; i++)
    {
        if(locclient[i].win == focuswin) 
        {
            idxcurrclient = i;
            break;
        }
    }

    int oldidx = idxcurrclient;

    int n = (int)locclientlen;
    int newidx = (idxcurrclient + arg->step + n) % n;

    for(unsigned int i = 0; i < clientlen; i++)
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

void closewin(struct args *arg)
{
    updateselmon();

    Window subwin = getfocusedwindow();
    if (subwin == None || subwin == DefaultRootWindow(dpy)) return;

    if (supportdelete(dpy, subwin, wmdeletewindow))
    {
        XEvent msg = {0};
        msg.xclient.type = ClientMessage;
        msg.xclient.window = subwin;
        msg.xclient.message_type = wmprotocols;
        msg.xclient.format = 32;
        msg.xclient.data.l[0] = (long)wmdeletewindow;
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

static bool isclient(Window w)
{
    for (unsigned int i = 0; i < clientlen; i++)
    {
        if (clients[i].win == w) return true;
    }
    return false;
}

static void arrange(void)
{
    for(unsigned int i = 0; i < monlen; i++)
    {
        if(mode == TILE) tileinmon(&mon[i]);
        else monocleinmon(&mon[i]);
    }
}

static bool isvisible(Window w)
{
    for (unsigned int i = 0; i < clientlen; i++)
    {
        if (clients[i].win == w) return clients[i].ws == actualws;
    }
    return false;
}

// le finestre degli altri ws vengono spostate fuori schermo:
// con XUnmapWindow arriverebbe un UnmapNotify e verrebbero rimosse
static void hidews(void)
{
    int offx = -2 * DisplayWidth(dpy, DefaultScreen(dpy));

    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].ws != actualws) XMoveWindow(dpy, clients[i].win, offx, 0);
    }
}

static void reassignfocus(struct monit *closedmon)
{
    if(isvisible(getfocusedwindow())) return;

    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;
    clientinmon(locclient, &locclientlen, closedmon);

    if(locclientlen > 0)
    {
        selmon = closedmon;
        XSetInputFocus(dpy, locclient[0].win, RevertToPointerRoot, CurrentTime);
        return;
    }

    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].ws == actualws)
        {
            selmon = clients[i].actualmon;
            XSetInputFocus(dpy, clients[i].win, RevertToPointerRoot, CurrentTime);
            return;
        }
    }

    // ws vuoto: il focus non deve restare su una finestra nascosta
    XSetInputFocus(dpy, DefaultRootWindow(dpy), RevertToPointerRoot, CurrentTime);
}

void changews(struct args *arg)
{
    if(arg->step < 0 || arg->step >= MAXWS || arg->step == actualws) return;

    updateselmon();
    actualws = arg->step;

    hidews();
    reassignfocus(selmon);
    arrange();
}

void moveclienttows(struct args *arg)
{
    if(arg->step < 0 || arg->step >= MAXWS || arg->step == actualws) return;

    updateselmon();
    Window focuswin = getfocusedwindow();

    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].win == focuswin)
        {
            clients[i].ws = arg->step;

            hidews();
            reassignfocus(selmon);
            arrange();
            return;
        }
    }
}

static void unmanageclients()
{
    for(unsigned int i = 0; i < clientlen; i++)
    {
        XUngrabButton(dpy, AnyButton, AnyModifier, clients[i].win);
        XUngrabKey(dpy, AnyKey, AnyModifier, clients[i].win);
    }
}

void quit(struct args *arg)
{
    if(!dpy) return;

    Window root = DefaultRootWindow(dpy);

    // riporto a schermo le finestre nascoste negli altri ws
    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].ws != actualws)
            XMoveWindow(dpy, clients[i].win, clients[i].actualmon->x, clients[i].actualmon->y);
    }
    XSync(dpy, False);

    XSetErrorHandler(NULL);

    XUngrabKey(dpy, AnyKey, AnyModifier, root);
    XUngrabButton(dpy, AnyButton, AnyModifier, root);
    XSelectInput(dpy, root, NoEventMask);

    unmanageclients();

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

                if(isclient(cr->window))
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
                    updateselmon();
                    insertclient(clients, &clientlen, ev.xmap.window);

                    for(unsigned int i = 0; i < clientlen; i++)
                    {
                        if(clients[i].win == ev.xmap.window)
                        {
                            clients[i].actualmon = selmon;
                            break;
                        }
                    }

                    XSetInputFocus(dpy, ev.xmap.window, RevertToPointerRoot, CurrentTime);

                    if (mode == TILE ) tileinmon(selmon);
                    else if (mode == MONOCLE) monocleinmon(selmon);

                }
            }
            break;

        case UnmapNotify:
        case DestroyNotify:
            {
                Window w = (ev.type == UnmapNotify) ? ev.xunmap.window : ev.xdestroywindow.window;

                if(!isclient(w)) break;
                struct monit *closedmon = NULL;
                for(unsigned int i = 0; i < clientlen; i++)
                {
                    if(clients[i].win == w) closedmon = clients[i].actualmon;
                }
                removeclient(clients, &clientlen, w);
                reassignfocus(closedmon);
                arrange();
                break;
            }
    }
}

void moveclientinmon(struct args *arg)
{
    updateselmon();

    if(arg->step < (int)monlen && arg->step >= 0)
    {
        Window focuswin = getfocusedwindow();

        if(focuswin == None || focuswin == DefaultRootWindow(dpy)) return;

        for(unsigned int i = 0; i < clientlen; i++)
        {
            if(clients[i].win == focuswin)
            {
                clients[i].actualmon = &mon[arg->step];
            }
        }
        //XSetInputFocus(dpy, focuswin, RevertToPointerRoot, CurrentTime);

        if (mode == TILE)
        {
            tileinmon(selmon);
            tileinmon(&mon[arg->step]);
        }
        else if (mode == MONOCLE)
        {
            monocleinmon(selmon);
            monocleinmon(&mon[arg->step]);
        }
    }
}

int main(void)
{
    XEvent ev;

    if(!(dpy = XOpenDisplay(0x0))) return 1;

    wmprotocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    wmdeletewindow = XInternAtom(dpy, "WM_DELETE_WINDOW", False);

    XSetErrorHandler(handlexerror);
    XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureRedirectMask | SubstructureNotifyMask);
    //XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureNotifyMask);
    XSync(dpy, False);

    signal(SIGCHLD, SIG_IGN);

    struct keyb keybs[] = 
    {
        { XKeysymToKeycode(dpy, XStringToKeysym("q")), MODMASK|ShiftMask, closewin,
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
            { .av = (char *[]){"alacritty", NULL} } 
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

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK, movefocus, 
            { .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK, movefocus, 
            { .av = NULL, .step = +1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK|ShiftMask, moveclient, 
            { .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK|ShiftMask, moveclient, 
            { .av = NULL, .step = +1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK|ShiftMask|ControlMask, moveclientinmon, 
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK|ShiftMask|ControlMask, moveclientinmon, 
            { .av = NULL, .step = 1 } 
        },

        // cambia ws
        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK, changews,
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK, changews,
            { .av = NULL, .step = 1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("3")), MODMASK, changews,
            { .av = NULL, .step = 2 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("4")), MODMASK, changews,
            { .av = NULL, .step = 3 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("5")), MODMASK, changews,
            { .av = NULL, .step = 4 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("6")), MODMASK, changews,
            { .av = NULL, .step = 5 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("7")), MODMASK, changews,
            { .av = NULL, .step = 6 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("8")), MODMASK, changews,
            { .av = NULL, .step = 7 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("9")), MODMASK, changews,
            { .av = NULL, .step = 8 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("3")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 2 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("4")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 3 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("5")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 4 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("6")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 5 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("7")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 6 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("8")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 7 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("9")), MODMASK|ShiftMask, moveclienttows,
            { .av = NULL, .step = 8 } 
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

    getmonitor(mon, &monlen);
    if (monlen == 0) 
    {
        mon[0] = (struct monit)
            { 
                0, 0, 0,
                DisplayWidth(dpy, DefaultScreen(dpy)),
                DisplayHeight(dpy, DefaultScreen(dpy)) 
            };
        monlen = 1;
    }
    scan(clients, &clientlen);

    if (monlen > 0) 
    {
        struct client locclient[MAXENTRY];
        unsigned int locclientlen = 0;
        clientinmon(locclient, &locclientlen, &mon[0]);
        if(locclientlen > 0)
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
        //for(unsigned int i = 0; i < clientlen; i++)
        //{
        //    printf("%p\n", clients[i].actualmon);
        //    printf("%d\n", clients[i].win);
        //    printf("\n");
        //}
        //printf("%d\n", clientlen);
        //
        //printf("\n\nmonitor\n");
        //for(unsigned int i = 0; i < monlen; i++)
        //{
        //    //printf("monitor con x(%d) y(%d), indice %d\n", mon[i].x, mon[i].y, i);
        //    printf("monitor con puntatore(%p), indice %d\n", &mon[i], i);
        //}
        //printf("%d\n", monlen);
        //printf("puntatore monitor attivo(%p)\n\n", selmon);
    }
}
