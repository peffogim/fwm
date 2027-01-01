#include <X11/X.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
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

Atom wmprotocols;
Atom wmdeletewindow;
Atom wmstate;
Atom wmfullscreen;
Atom netwmcheck;
Atom netsupported;
Atom netclientlist;
Atom netactivewindow;
Atom netnumberofdesktops;
Atom netcurrentdesktop;
Atom netdesktopnames;

Atom typeprop;
Atom dockatom;
Atom netstrutpartial;
Atom netstrut;

Window wmcheckwin;

#define CLEANMASK(mask) ((mask) & ~(numlockmask | LockMask))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

// #define MODMASK Mod1Mask
#define MODMASK Mod4Mask
#define MAXENTRY 30
#define MAXWS 9
#define BRDPIX 2
#define MAXDOCK 4
enum modes

{
    TILE,
    MONOCLE
};

enum modes mode = TILE;
int actualws = 0;

static Window dockwins[MAXDOCK];
static unsigned int docklen = 0;

unsigned int pad = 80, hpad = 80, innerpad = 20;
const char *names = "!\0" "@\0" "#\0" "$\0" "%\0" "^\0" "&\0" "*\0" "(\0";

static unsigned int numlockmask = 0;

// stack fact
double sfact = 0.5;

Display * dpy;

struct client
{
    Window win;
    int ws;
    int isfullscreen;
    struct monit *actualmon;
};

struct client clients[MAXENTRY];
Window selwin;
unsigned int clientlen;

struct monit
{
    unsigned int id;
    int x, y;
    unsigned int w, h;
    int left, right, top, bottom;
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

// dock

static bool isdockwin(Window w)
{
    for(unsigned int i = 0; i < docklen; i++) 
    {
        if(dockwins[i] == w) return true;
    }
    return false;
}

static void adddockwin(Window w)
{
    if(w == None || isdockwin(w) || docklen >= MAXDOCK) return;
    dockwins[docklen++] = w;
    //XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask);
}

static void removedockwin(Window w)
{
    for(unsigned int i = 0; i < docklen; i++) 
    {
        if(dockwins[i] == w)
        {
            dockwins[i] = dockwins[--docklen];
            dockwins[docklen] = None;
            return;
        }
    }
}

// EWMH

static bool isdock(Window win)
{
    if(win == None) return false;

    Atom actualtype;
    int actualformat;
    unsigned long nitems, bytesafter;
    unsigned char *prop = NULL;

    if(XGetWindowProperty(dpy, win, typeprop, 0, 1, False, XA_ATOM,
                           &actualtype, &actualformat, &nitems, &bytesafter,
                           &prop) == Success && prop)
    {
        Atom wtype = *(Atom *)prop;
        XFree(prop);
        if(wtype == dockatom) return true;
    }

    return false;
} 

static void updateclist(void)
{
    Window root = DefaultRootWindow(dpy);
    Window list[MAXENTRY];
    unsigned int n = 0;

    for(unsigned int i = 0; i < clientlen && n < MAXENTRY; i++) 
    {
        if(clients[i].win != None) 
        {
            list[n++] = clients[i].win;
        }
    }

    XChangeProperty(dpy, root, netclientlist, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)list, (int)n);
}

static void updateactwin(void)
{
    Window root = DefaultRootWindow(dpy);
    Window w = (selwin != None) ? selwin : None;
    XChangeProperty(dpy, root, netactivewindow, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)&w, (w != None) ? 1 : 0);
}

static void updatecurrws(void)
{
    Window root = DefaultRootWindow(dpy);
    long cur = actualws;
    XChangeProperty(dpy, root, netcurrentdesktop, XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&cur, 1);
}

// EWMH

static void updatenumlockmask(void)
{
    numlockmask = 0;
    XModifierKeymap *modmap = XGetModifierMapping(dpy);
    if(!modmap) return;

    KeyCode numlock = XKeysymToKeycode(dpy, XK_Num_Lock);
    if(numlock != 0) 
    {
        for(int i = 0; i < 8; i++) 
        {
            for(int j = 0; j < modmap->max_keypermod; j++)
            {
                if(modmap->modifiermap[i * modmap->max_keypermod + j] == numlock) 
                {
                    numlockmask = (1u << i);
                }
            }
        }
    }
    XFreeModifiermap(modmap);
}

// here to change border color
static unsigned long defaultbordercolor(void)
{
    return WhitePixel(dpy, DefaultScreen(dpy));
}

static void setborder(Window win, unsigned int width)
{
    if(win == None || win == DefaultRootWindow(dpy)) return;

    XWindowChanges wc = { .border_width = (int)width };
    XConfigureWindow(dpy, win, CWBorderWidth, &wc);

    XSetWindowAttributes attr = {0};
    attr.border_pixel = defaultbordercolor();
    XChangeWindowAttributes(dpy, win, CWBorderPixel, &attr);
}

static void focus(Window w)
{
    if(w == None || isdock(w)) return;

    if(selwin != None && selwin != w) 
    {
        setborder(selwin, 0);
    }
    selwin = w;

    if(selwin == None) 
    {
        XSetInputFocus(dpy, DefaultRootWindow(dpy), RevertToPointerRoot, CurrentTime);
        return;
    }

    XSetInputFocus(dpy, selwin, RevertToPointerRoot, CurrentTime);
    setborder(selwin, BRDPIX);

    updateactwin();
}

static Window toplevelof(Window w) 
{
    Window root = DefaultRootWindow(dpy);
    Window rootr = None;

    if(w == None || w == PointerRoot || w == root) return None;

    Window parent = None;
    Window *children = NULL;
    unsigned int nchildren = 0;

    while (w != root && XQueryTree(dpy, w, &rootr, &parent, &children, &nchildren) != 0) 
    {
        if(children) 
        {
            XFree(children);
            children = NULL;
        }
        if(parent == root || parent == None) return w;
        w = parent;
    }

    return None;
}

Window getfocusedwindow() 
{
    return selwin;
}

static bool wininmon(Window win, struct monit mon)
{
    Window root; 

    if(win == None || win == PointerRoot) return false;

    int x, y;
    unsigned int w, h, borderwidth = 0, depth = 0;

    if(!XGetGeometry(dpy, win, &root, &x, &y, &w, &h, &borderwidth, &depth)) return false;

    int tempx = x + (int)(w / 2);
    int tempy = y + (int)(h / 2);

    return (tempx >= mon.x && tempx < mon.x + (int)mon.w && tempy >= mon.y && tempy < mon.y + (int)mon.h);
}

static void updatestruts(void)
{
    for(unsigned int i = 0; i < monlen; i++) 
    {
        mon[i].left = mon[i].right = mon[i].top = mon[i].bottom = 0;
    }

    Window root = DefaultRootWindow(dpy);
    Window rootret, parentret, *wins = NULL;
    unsigned int n = 0;

    if(!XQueryTree(dpy, root, &rootret, &parentret, &wins, &n)) return;

    for(unsigned int i = 0; i < n; i++) 
    {
        Atom actualtype;
        int actualformat;
        unsigned long nitems, bytesafter;
        unsigned char *prop = NULL;

        int res = XGetWindowProperty(dpy, wins[i], netstrutpartial, 0, 12, False, XA_CARDINAL,
                &actualtype, &actualformat, &nitems, &bytesafter, &prop);
        if(res != Success || !prop || nitems < 4)
        {
            if(prop)
            {
                XFree(prop);
                prop = NULL;
            }
            res = XGetWindowProperty(dpy, wins[i], netstrut, 0, 4, False, XA_CARDINAL,
                    &actualtype, &actualformat, &nitems, &bytesafter, &prop);
        }

        if(res == Success && prop && nitems >= 4) 
        {
            struct monit *m = &mon[0];
            for(unsigned int j = 0; j < monlen; j++) 
            {
                if(wininmon(wins[i], mon[j])) 
                {
                    m = &mon[j];
                    break;
                }
            }

                int scr = DefaultScreen(dpy);
                int sw  = DisplayWidth(dpy, scr);
                int sh  = DisplayHeight(dpy, scr);

                long *s = (long *)prop;
                int left   = (int)s[0] - m->x;
                int right  = (int)s[1] - (sw - (m->x + (int)m->w));
                int top    = (int)s[2] - m->y;
                int bottom = (int)s[3] - (sh - (m->y + (int)m->h));

                if (left   < 0) left   = 0;
                if (right  < 0) right  = 0;
                if (top    < 0) top    = 0;
                if (bottom < 0) bottom = 0;

                m->left = left;
                m->right = right;
                m->top = top;
                m->bottom = bottom;
        }

        if(prop) XFree(prop);
    }

    if(wins) XFree(wins);
}

static void updateselmon(void)
{
    Window f = getfocusedwindow();
    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].win == f) 
        { 
            selmon = clients[i].actualmon; 
            return; 
        }
    }
}

static void getmonitor(struct monit list[], unsigned int *listlen)
{
    int eventbase, errorbase;
    if(XineramaQueryExtension(dpy, &eventbase, &errorbase) && XineramaIsActive(dpy)) 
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

static int handlexerror(Display *d, XErrorEvent *e)
{
    if(e->error_code == BadWindow) return 0;
    char buf[128];
    XGetErrorText(d, e->error_code, buf, sizeof(buf));
    fprintf(stderr, "X error: %s (req %d, res 0x%lx)\n",
            buf, e->request_code, e->resourceid);
    return 0;
}

static void defrag(struct client cls[MAXENTRY], unsigned int *clslen)
{
    if(clslen == NULL) return;

    unsigned int limit = (*clslen < MAXENTRY) ? *clslen : MAXENTRY;
    unsigned int writeidx = 0;

    for(unsigned int i = 0; i < limit; i++) 
    {
        if(cls[i].win != None) cls[writeidx++] = cls[i];
    }

    for(unsigned int i = writeidx; i < MAXENTRY; i++) cls[i].win = None;

    *clslen = writeidx;

    updateclist();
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
    if(!locclient || !locclientlen) return;
    if(*locclientlen >= MAXENTRY) return;
    if(win == None || win == DefaultRootWindow(dpy) || isdock(win)) return;

    XWindowAttributes wa;
    if(!XGetWindowAttributes(dpy, win, &wa)) return;

    if(wa.override_redirect || wa.class != InputOutput || wa.map_state != IsViewable) return;

    for(unsigned int i = 0; i < *locclientlen; i++)
    {
        if(locclient[i].win == win) return;
    }

    for(unsigned int i = *locclientlen; i > 0; i--)
    {
        locclient[i] = locclient[i - 1];
    }

    locclient[0].win = win;
    locclient[0].ws = actualws;
    locclient[0].actualmon = selmon;
    locclient[0].isfullscreen = 0;
    (*locclientlen)++;

    updateclist();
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

void setfullscreen(struct client *c, int fullscreen);

static void monocleinmon(struct monit *mon)
{
    if(monlen == 0) return;

    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;

    clientinmon(locclient, &locclientlen, mon);
    if(locclientlen == 0) return;

    Window focus = getfocusedwindow();
    Window subwin = locclient[0].win;

    int ux = mon->x + mon->left;
    int uy = mon->y + mon->top;
    unsigned int uw = (mon->w > (unsigned int)(mon->left + mon->right)) ? (mon->w - mon->left - mon->right) : 1;
    unsigned int uh = (mon->h > (unsigned int)(mon->top + mon->bottom)) ? (mon->h - mon->top - mon->bottom) : 1;

    // tutte le finestre prendono la stessa area, cosi' nessuna
    // resta fuori schermo dopo un cambio di ws
    for(unsigned int i = 0; i < locclientlen; i++)
    {
        if(locclient[i].isfullscreen == 1)
        {
            setfullscreen(&locclient[i], 1);
            subwin = locclient[i].win;
            break;
        }

        if(locclient[i].win == focus) subwin = focus;
        XMoveResizeWindow(dpy, locclient[i].win, ux + pad / 2, uy + hpad / 2, uw - pad - 2 * BRDPIX, uh - hpad - 2 * BRDPIX);
    }

    XRaiseWindow(dpy, subwin);
}

void monocle(struct args *arg)
{
    (void)arg;
    updateselmon();
    mode = MONOCLE;
    monocleinmon(selmon);
}

static void tileinmon(struct monit *mon)
{
    if(monlen == 0) return;

    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;

    clientinmon(locclient, &locclientlen, mon);

    if(locclientlen == 1) 
    {
        monocleinmon(mon);
        mode = TILE;
        return;
    }

    // area let to the rightest window
    // that i handle as the "master"
    // so the area that he cover is the actual monitor area
    // less the stack one
    //
    // the stack is to the left, where the new window append;
    // the right is where the oldest live

    int ux = mon->x + mon->left;
    int uy = mon->y + mon->top;
    unsigned int uw = (mon->w > (unsigned int)(mon->left + mon->right)) ? (mon->w - mon->left - mon->right) : 1;
    unsigned int uh = (mon->h > (unsigned int)(mon->top + mon->bottom)) ? (mon->h - mon->top - mon->bottom) : 1;

    int masterarea = uw - (sfact * uw);

    if(locclientlen == 0 || (((int)uw - masterarea) / ((int)locclientlen - 1)) < 1) return;

    int widthclient = ((int)uw - masterarea) / ((int)locclientlen - 1) - (int)innerpad;
    if(widthclient < 1) widthclient = 1;

    Window focuswin = getfocusedwindow();

    for(unsigned int i = 0; i < locclientlen - 1; i++)
    {
        if(locclient[i].win == None) continue;
        if(locclient[i].isfullscreen == 1)
        {
            setfullscreen(&locclient[i], 1);
            break;
        }

        int tempw = (int)widthclient - (int)((locclient[i].win == focuswin) ? 
                (2 * BRDPIX) : (0));

        int temph = (int)(uh - hpad) - (int)((locclient[i].win == focuswin) ? 
                (2 * BRDPIX) : (0));

        int tempx = ux + pad / 2 + ((widthclient + innerpad) * i);
        int tempy = uy + hpad / 2;

        XMoveResizeWindow(dpy, locclient[i].win,
                tempx,
                tempy,
                tempw,
                temph
        );

    }

    if(locclient[locclientlen - 1].win == None) return;
    if(locclient[locclientlen - 1].isfullscreen == 1)
    {
        setfullscreen(&locclient[locclientlen - 1], 1);
        return;
    }

    int tempw = (int)(((int)uw - ((int)uw - masterarea)) - (int)pad) - (int)((locclient[locclientlen - 1].win == focuswin) ? 
            (2 * BRDPIX) : (0));

    int temph = (int)(uh - hpad) - (int)((locclient[locclientlen - 1].win == focuswin) ? 
            (2 * BRDPIX) : (0));

    XMoveResizeWindow(dpy, locclient[locclientlen - 1].win,
            ux + pad / 2 + ((int)uw - (int)masterarea),
            uy + hpad / 2,
            tempw,
            temph
            );

}

void tile(struct args *arg) 
{
    (void)arg;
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
    Window rootreturn, parentreturn, *wins = NULL;

    unsigned int n = 0;
    unsigned int len = 0;

    XQueryTree(dpy, root, &rootreturn, &parentreturn, &wins, &n);

    for(unsigned int i = 0; i < n && len < MAXENTRY; i++) 
    {
        XWindowAttributes a;
        if(XGetWindowAttributes(dpy, wins[i], &a) &&
                !a.override_redirect && a.class == InputOutput &&
                a.map_state == IsViewable && !isdock(wins[i])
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
    if(wins) XFree(wins);


    updateclist();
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

    if(locclientlen == 0) return;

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
    int idxnewclient = (idxcurrclient + arg->step + n) % n;

    focus(locclient[idxnewclient].win);

    if(mode == MONOCLE) monocle(NULL);
    if(mode == TILE) tile(NULL);

}

void moveclient(struct args *arg)
{
    updateselmon();

    struct client locclient[MAXENTRY];
    unsigned int locclientlen;
    clientinmon(locclient, &locclientlen, selmon);

    if(locclientlen == 0) return;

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
            clients[i].isfullscreen = locclient[oldidx].isfullscreen;

        }
        else if(clients[i].win == locclient[oldidx].win)
        {
            clients[i].win = locclient[newidx].win;
            clients[i].isfullscreen = locclient[newidx].isfullscreen;
        }
    }

    if(mode == TILE) tile(NULL);
}

void closewin(struct args *arg)
{
    (void)arg;
    updateselmon();

    Window subwin = getfocusedwindow();
    if(subwin == None || subwin == DefaultRootWindow(dpy)) return;

    if(supportdelete(dpy, subwin, wmdeletewindow))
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
    if(!arg || !arg->av || !arg->av[0])
        return;

    pid_t pid = fork();
    if(pid < 0) 
    {
        perror("fork");
        return;
    }

    if(pid == 0) 
    {
        // restore the correct signal for the
        // executed app
        
        signal(SIGCHLD, SIG_DFL);
        if(dpy) close(ConnectionNumber(dpy));
        setsid();
        execvp(arg->av[0], arg->av);
        perror("execvp");
        _exit(127);
    }
}

static bool isclient(Window w)
{
    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].win == w) return true;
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
    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].win == w) return clients[i].ws == actualws;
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

static void assignfocus(struct monit *mon)
{
    struct client locclient[MAXENTRY];
    unsigned int locclientlen = 0;
    clientinmon(locclient, &locclientlen, mon);

    if(locclientlen > 0)
    {
        selmon = mon;
        focus(locclient[0].win);
        return;
    }

    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].ws == actualws)
        {
            selmon = clients[i].actualmon;
            focus(clients[i].win);
            return;
        }
    }

    // empty workspace
    selwin = None;
    XSetInputFocus(dpy, DefaultRootWindow(dpy), RevertToPointerRoot, CurrentTime);
}

static void reassignfocus(struct monit *closedmon)
{
    if(isvisible(getfocusedwindow())) return;
    assignfocus(closedmon);
}

void movefocusinmon(struct args *arg)
{
    if(arg->step < 0 || arg->step >= (int)monlen) return;
    assignfocus(&mon[arg->step]);
}

void changews(struct args *arg)
{
    if(arg->step < 0 || arg->step >= MAXWS || arg->step == actualws) return;

    updateselmon();
    actualws = arg->step;

    updatecurrws();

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
    (void)arg;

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

    XDeleteProperty(dpy, DefaultRootWindow(dpy), netwmcheck);
    XDestroyWindow(dpy, wmcheckwin);

    XSync(dpy, False);
    XCloseDisplay(dpy);

    exit(0);
}

void setfullscreen(struct client *c, int fullscreen)
{
    if(!c) return;
    struct monit *m = c->actualmon ? c->actualmon : selmon;

    if(fullscreen && !c->isfullscreen)
    {
        XChangeProperty(dpy, c->win, wmstate, XA_ATOM, 32,
                        PropModeReplace, (unsigned char*)&wmfullscreen, 1);
        c->isfullscreen = 1;

        if(c->ws == actualws)
        {
            setborder(c->win, 0);
            XMoveResizeWindow(dpy, c->win, m->x, m->y, m->w, m->h);
            XRaiseWindow(dpy, c->win);
            XFlush(dpy);
        }
    }
    else if(!fullscreen && c->isfullscreen)
    {
        XDeleteProperty(dpy, c->win, wmstate);
        c->isfullscreen = 0;

        assignfocus(m);

        if(mode == MONOCLE) monocleinmon(m);
        if(mode == TILE) tileinmon(m);
        XFlush(dpy);
    }
    else if(fullscreen && c->isfullscreen)
    {
        if(c->ws == actualws)
        {
            setborder(c->win, 0);
            XMoveResizeWindow(dpy, c->win, m->x, m->y, m->w, m->h);
            XRaiseWindow(dpy, c->win);
            XFlush(dpy);
        }
    }
}

struct client *wintoclient(Window w)
{
    for(unsigned int i = 0; i < clientlen; i++)
    {
        if(clients[i].win == w)
        {
            return &clients[i];
        }
    }

    return NULL;
}

void manage(XEvent ev)
{

    XWindowAttributes wa;

    switch (ev.type) 
    {
        case ClientMessage:
            XClientMessageEvent *cm = &ev.xclient;

            char *mname = XGetAtomName(dpy, cm->message_type);
            char *a1name = (cm->data.l[1]) ? XGetAtomName(dpy, (Atom)cm->data.l[1]) : NULL;
            char *a2name = (cm->data.l[2]) ? XGetAtomName(dpy, (Atom)cm->data.l[2]) : NULL;

            if(mname) XFree(mname);
            if(a1name) XFree(a1name);
            if(a2name) XFree(a2name);

            if(cm->message_type == wmstate)
            {
                Atom a1 = (Atom)cm->data.l[1];
                Atom a2 = (Atom)cm->data.l[2];

                if(a1 == wmfullscreen || a2 == wmfullscreen)
                {
                    long action = cm->data.l[0]; /* 0=remove, 1=add, 2=toggle */

                    struct client *c = wintoclient(cm->window);
                    if(!c)
                    {
                        Window top = toplevelof(cm->window);
                        if(top != None) c = wintoclient(top);
                    }
                    if(!c) break;

                    if(action == 0) setfullscreen(c, 0);
                    else if(action == 1) setfullscreen(c, 1);
                    else if(action == 2) setfullscreen(c, !c->isfullscreen);
                }
            }
            break;
        case MapRequest:
            // Filtra override_redirect (menu/tooltip non vanno gestiti come client)
            if(!XGetWindowAttributes(dpy, ev.xmaprequest.window, &wa) || wa.override_redirect) break;
            XMapWindow(dpy, ev.xmaprequest.window);
            break;
        case ConfigureRequest:
            {
                XConfigureRequestEvent *cr = &ev.xconfigurerequest;

                if(isclient(cr->window))
                {
                    XWindowAttributes a;
                    if(XGetWindowAttributes(dpy, cr->window, &a))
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
                if(XGetWindowAttributes(dpy, ev.xmap.window, &wa) &&
                        !wa.override_redirect &&
                        wa.class == InputOutput &&
                        wa.map_state == IsViewable)
                {
                    if(isdock(ev.xmap.window))
                    {
                        adddockwin(ev.xmap.window);
                        updatestruts();
                        arrange();
                        break;
                    }

                    updateselmon();
                    insertclient(clients, &clientlen, ev.xmap.window);

                    bool found = false;
                    struct client locclient[MAXENTRY];
                    unsigned int locclientlen = 0;
                    clientinmon(locclient, &locclientlen, selmon);

                    for(unsigned int i = 0; i < locclientlen; i++)
                    {
                        if(locclient[i].isfullscreen)
                        {
                            found = true;
                            break;
                        }
                    }

                    if(!found)
                    {

                        focus(ev.xmap.window);
                    }

                    if(mode == TILE ) tileinmon(selmon);
                    else if(mode == MONOCLE) monocleinmon(selmon);
                }
            }
            break;

        case UnmapNotify:
        case DestroyNotify:
            {
                Window w = (ev.type == UnmapNotify) ? ev.xunmap.window : ev.xdestroywindow.window;

                if(isdockwin(w))
                {
                    removedockwin(w);
                    updatestruts();
                    arrange();
                }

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

        if(mode == TILE)
        {
            tileinmon(selmon);
            tileinmon(&mon[arg->step]);
        }
        else if(mode == MONOCLE)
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

    wmprotocols        = XInternAtom(dpy, "WM_PROTOCOLS", False);
    wmdeletewindow     = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    wmstate            = XInternAtom(dpy, "_NET_WM_STATE", False);
    wmfullscreen       = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    netwmcheck         = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
    netsupported       = XInternAtom(dpy, "_NET_SUPPORTED", False);
    netclientlist      = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    netactivewindow    = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    netnumberofdesktops= XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    netcurrentdesktop  = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    netdesktopnames    = XInternAtom(dpy, "_NET_DESKTOP_NAMES", False);

    typeprop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    dockatom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    netstrutpartial = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
    netstrut = XInternAtom(dpy, "_NET_WM_STRUT", False);


    Window root = DefaultRootWindow(dpy);
    wmcheckwin = XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, 0);
    Atom netwmname = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom utf8string = XInternAtom(dpy, "UTF8_STRING", False);

    XChangeProperty(dpy, wmcheckwin, netwmcheck, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)&wmcheckwin, 1);
    XChangeProperty(dpy, wmcheckwin, netwmname, utf8string, 8,
                    PropModeReplace, (unsigned char *)"fwm", 3);
    XChangeProperty(dpy, root, netwmcheck, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)&wmcheckwin, 1);

    Atom supported[] = 
    {
        netwmcheck,
        netsupported,
        wmstate,
        wmfullscreen,
        netclientlist,
        netactivewindow,
        netnumberofdesktops,
        netcurrentdesktop,
        netdesktopnames
    };

    XChangeProperty(dpy, root, netsupported, XA_ATOM, 32,
                    PropModeReplace, (unsigned char *)supported,
                    sizeof(supported) / sizeof(supported[0]));

    long ndesktops = MAXWS;
    XChangeProperty(dpy, root, netnumberofdesktops, XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&ndesktops, 1);

    long cur = actualws;
    XChangeProperty(dpy, root, netcurrentdesktop, XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&cur, 1);

    XChangeProperty(dpy, root, netdesktopnames, utf8string, 8,
                    PropModeReplace, (unsigned char *)names, 18);

    XChangeProperty(dpy, root, netclientlist, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)NULL, 0);

    XChangeProperty(dpy, root, netactivewindow, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)NULL, 0);                   

    XSetErrorHandler(handlexerror);
    XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureRedirectMask | SubstructureNotifyMask);
    //XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureNotifyMask);
    XSync(dpy, False);

    signal(SIGCHLD, SIG_IGN);

    selwin = None;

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

        // monitor keybs 
        // if you have more than 2 monitor you should set those up
        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK|ShiftMask|ControlMask, moveclientinmon, 
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK|ShiftMask|ControlMask, moveclientinmon, 
            { .av = NULL, .step = 1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("1")), MODMASK|ControlMask, movefocusinmon, 
            { .av = NULL, .step = 0 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("2")), MODMASK|ControlMask, movefocusinmon, 
            { .av = NULL, .step = 1 } 
        },

        // switch workspace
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


    updatenumlockmask();
    unsigned int modifiers[] = { 0, LockMask, numlockmask, LockMask | numlockmask };

    for(int i = 0; i < kblen; i++) 
    {
        unsigned int basemask = CLEANMASK(keybs[i].mask);
        for(size_t m = 0; m < sizeof(modifiers) / sizeof(modifiers[0]); m++) 
        {
            XGrabKey(dpy, keybs[i].keycode, basemask | modifiers[m],
                    root, True, GrabModeAsync, GrabModeAsync);
        }
    }

    XGrabButton(dpy, 1, MODMASK, DefaultRootWindow(dpy), True,
            ButtonPressMask|ButtonReleaseMask|PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None);

    getmonitor(mon, &monlen);
    updatestruts();

    if(monlen == 0) 
    {
        mon[0] = (struct monit)
            { 
                0, 0, 0,
                DisplayWidth(dpy, DefaultScreen(dpy)),
                DisplayHeight(dpy, DefaultScreen(dpy)),
                0, 0, 0, 0
            };
        monlen = 1;
    }
    scan(clients, &clientlen);
    if(monlen > 0) 
    {
        struct client locclient[MAXENTRY];
        unsigned int locclientlen = 0;
        clientinmon(locclient, &locclientlen, &mon[0]);
        if(locclientlen > 0)
        {
            focus(locclient[0].win);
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
                if(ev.xkey.keycode == keybs[i].keycode && CLEANMASK(ev.xkey.state) == CLEANMASK(keybs[i].mask))
                {
                    keybs[i].task(&keybs[i].arg);
                }
            }


        }
        else if(ev.type == ButtonPress)
        {
            if(ev.xbutton.subwindow != None)
            {
                 
                focus(ev.xbutton.subwindow);
                
                if(mode == MONOCLE) monocle(NULL);
                if(mode == TILE) tile(NULL);
            }
        }

        // printf("\n\nclients\n");
        // for(unsigned int i = 0; i < clientlen; i++)
        // {
        //     // printf("%p\n", clients[i].actualmon);
        //     printf("%d\n", clients[i].win);
        //     printf("\n");
        // }
        // printf("%d\n", clientlen);
        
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
