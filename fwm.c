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

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MODMASK Mod1Mask
#define MAXENTRY 30

#define TILE 1
#define MONOCLE 2
#define FLOATING 3

int mode = 0;

unsigned int pad = 10, hpad = 30;

int masterPad = 0;

Display * dpy;

Window client[MAXENTRY];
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
    Window win;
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

static void updateSelmon()
{
    int tempx = 0, tempy = 0;
    int win_x = 0, win_y = 0;
    unsigned int mask = 0;
    Window root_return, child_return;

    if (XQueryPointer(dpy, DefaultRootWindow(dpy),
                &root_return, &child_return,
                &tempx, &tempy,
                &win_x, &win_y,
                &mask))
    {
        // x e y sono le coordinate assolute rispetto alla root window (intero schermo/Xinerama)
        // win_x e win_y sono relative alla finestra passata (qui DefaultRootWindow, quindi uguali a x e y)
        // child_return è la finestra figlia diretta sotto il cursore (se presente)
    }

    //printf("\n\n");
    for (unsigned int i = 0; i < monLen; i++) 
    {
        //printf("checking se finestra con x(%d) y(%d) appartiene a monitor con x(%d) y(%d) e w(%d) h(%d)\n", 
        //         tempx, tempy, mon[i].x, mon[i].y, mon[i].x + mon[i].w, mon[i].y + mon[i].h);

        if (tempx >= mon[i].x && tempx < mon[i].x + (int)mon[i].w &&
                tempy >= mon[i].y && tempy < mon[i].y + (int)mon[i].h) 
        {
            //printf("finestra appartiene a monitor con indice(%d)\n", i);

            selmon = &mon[i];
            break;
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
            for(int i = 0; i < count; i++) 
            {
                list[i].id = screens[i].screen_number;
                list[i].w = screens[i].width;
                list[i].h = screens[i].height;
                list[i].x = screens[i].x_org;
                list[i].y = screens[i].y_org;
            }
            *listLen = count;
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

static void defrag(Window cls[MAXENTRY], unsigned int *clsLen)
{
    if (clsLen == NULL) return;

    unsigned int limit = (*clsLen < MAXENTRY) ? *clsLen : MAXENTRY;
    unsigned int writeIdx = 0;

    for (unsigned int i = 0; i < limit; i++) 
    {
        if (cls[i] != None) cls[writeIdx++] = cls[i];
    }

    for (unsigned int i = writeIdx; i < MAXENTRY; i++) cls[i] = None;

    *clsLen = writeIdx;
}

static void clientInMon(Window locclient[MAXENTRY], unsigned int *locclientLen, struct monit mon)
{
    *locclientLen = 0;

    Window root;
    int x, y;
    unsigned int w, h, borderWidth, depth;

    for(unsigned int i = 0; i < clientLen; i++)
    {
        if(winInMon(client[i], mon))
        {
            if(client[i] == None) continue;
            if (!XGetGeometry(dpy, client[i], &root, &x, &y, &w, &h, &borderWidth, &depth))
            {
                client[i] = None;
            }else
            {
                locclient[(*locclientLen)++] = client[i];
            }
        }
    }

    defrag(locclient, locclientLen);
}

static void insertClient(Window locclient[MAXENTRY], unsigned int *locclientLen, Window win)
{

    if (!locclient || !locclientLen) return;
    if (*locclientLen >= MAXENTRY) return;
    if (win == None || win == DefaultRootWindow(dpy)) return;


    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, win, &wa)) return;


    if (wa.override_redirect || wa.class != InputOutput || wa.map_state != IsViewable) return;

    for (unsigned int i = 0; i < *locclientLen; i++)
    {
        if (locclient[i] == win) return;
    }


    for (unsigned int i = *locclientLen; i > 0; i--)
    {
        locclient[i] = locclient[i - 1];
    }

    locclient[0] = win;
    (*locclientLen)++;
}

static void removeClient(Window locclient[MAXENTRY], unsigned int *locclientLen, Window win)
{
    bool removed = false;
    for (unsigned int i = 0; i < *locclientLen; i++)
    {
        if (locclient[i] == win)
        {
            locclient[i] = None;
            removed = true;
        }
    }

    if (removed) defrag(locclient, locclientLen);
}

void tile(struct args *arg) 
{
    if (monLen == 0) return;

    mode = TILE;

    updateSelmon();
    unsigned int w, h;

    Window locclient[MAXENTRY];
    unsigned int locclientLen = 0;

    clientInMon(locclient, &locclientLen, *selmon);

    w = selmon->w;
    h = selmon->h;

    if(locclientLen == 0 || ((w - masterPad) / locclientLen) < 1) return;

    unsigned int cont = 0;

    for(unsigned int i = 0; i <= w && cont < locclientLen; i += ((w - masterPad) / locclientLen))
    {

        if(locclient[cont] == None) break;

        //printf("%d\n", pad / 2 + i);
        //printf("%d\n", hpad / 2);
        //printf("%d\n", w / clientLen - pad);
        //printf("%d\n", h - hpad);

        int widthclient;

        if(cont == locclientLen - 1)
        {
            widthclient = w - i - pad;
        }else
        {
            widthclient = (w - masterPad) / locclientLen - pad;
        }

        XMoveResizeWindow(dpy, locclient[cont],
                selmon->x + pad / 2 + i,
                selmon->y + hpad / 2,
                widthclient,
                h - hpad
        );

        //printf("i <= w, %d <= %d\n", i, w);
        //printf("i < clientLen, %d < %d\n", cont - 1, clientLen);
        //printf("null client[%d] ", cont);
        //printf("%s", (client[cont] == None) ? "true\n" : "false\n");
        //printf("%s", ((i + w / clientLen) <= w && cont < clientLen) ? "true\n\n" : "false\n\n");

        cont++;
    }
}

void resize(struct args *arg)
{
    Window locclient[MAXENTRY];
    unsigned int locclientLen = 0;

    updateSelmon();
    clientInMon(locclient, &locclientLen, *selmon);

    if(locclientLen == 0) return;

    Window root;
    int x, y;
    unsigned int w, h, border_width = 0, depth = 0;
    
    if (!XGetGeometry(dpy, locclient[locclientLen - 1], &root, &x, &y, &w, &h, &border_width, &depth)) return;

    if(mode == TILE 
            && w + arg->step < ((selmon->w) * 0.8)
            && w + arg->step > ((selmon->w) * 0.2)
            ) 
    {
        masterPad += arg->step;
        tile(NULL);
    }

}


static void scan(Window cls[MAXENTRY], unsigned int *clsLen)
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
            cls[len++] = wins[i];
        }
    }

    *clsLen = len;
    if (wins) XFree(wins);
}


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

void monocle(struct args *arg)
{
    mode = MONOCLE;

    if (monLen == 0) return;

    updateSelmon();
    Window subwin = getFocusedWindow();
    if(subwin == None || subwin == DefaultRootWindow(dpy)) return;

    XMoveResizeWindow(dpy, subwin, selmon->x + pad / 2, selmon->y + hpad / 2, selmon->w - pad, selmon->h - hpad);
    XRaiseWindow(dpy, subwin);
}


void moveFocus(struct args *arg)
{
    updateSelmon();

    Window locclient[MAXENTRY];
    unsigned int locclientLen;
    clientInMon(locclient, &locclientLen, *selmon);

    if (locclientLen == 0) return;

    Window focusWin = getFocusedWindow();
    int idxCurrClient = 0;

    for(unsigned int i = 0; i < locclientLen; i++)
    {
        if(locclient[i] == focusWin) 
        {
            idxCurrClient = i;
            break;
        }
    }

    int n = (int)locclientLen;
    idxCurrClient = (idxCurrClient + arg->step + n) % n;

    //printf("\n\nselmon->idxCurrClient %d\n\n", selmon->idxCurrClient);

    XSetInputFocus(dpy, locclient[idxCurrClient], RevertToPointerRoot, CurrentTime);

    if(mode == MONOCLE) monocle(NULL);

}

void moveClient(struct args *arg)
{
    updateSelmon();

    Window locclient[MAXENTRY];
    unsigned int locclientLen;
    clientInMon(locclient, &locclientLen, *selmon);

    if (locclientLen == 0) return;

    //printf("changing\n");
    //for(int i = 0; i < locclientLen; i++) printf("locclient[i](%d)\n", (int)locclient[i]);
    //printf("\n");

    Window focusWin = getFocusedWindow();
    int idxCurrClient = 0;

    for(unsigned int i = 0; i < locclientLen; i++)
    {
        if(locclient[i] == focusWin) 
        {
            idxCurrClient = i;
            break;
        }
    }

    int oldidx = idxCurrClient;

    int n = (int)locclientLen;
    int newidx = idxCurrClient = (idxCurrClient + arg->step + n) % n;

    for(unsigned int i = 0; i < clientLen; i++)
    {
        if(client[i] == locclient[newidx])
        {
            client[i] = locclient[oldidx];

        }else if(client[i] == locclient[oldidx])
        {
            client[i] = locclient[newidx];
        }
    }

    //printf("changed\n");
    //for(int i = 0; i < locclientLen; i++) printf("locclient[i](%d)\n", (int)locclient[i]);
    //printf("\n");

    if(mode == TILE) tile(NULL);
}

void closeWin(struct args *arg)
{
    updateSelmon();

    //printf("\nprima di rompere selmon->idxCurrClient(%d)\n", selmon->idxCurrClient);

    Window subwin = getFocusedWindow();
    if (subwin == None || subwin == DefaultRootWindow(dpy)) return;

    Atom wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);

    if (supportDelete(dpy, subwin, wm_delete_window))
    {
        XEvent msg = {0};
        msg.xclient.type = ClientMessage;
        msg.xclient.window = subwin;
        msg.xclient.message_type = wm_protocols;
        msg.xclient.format = 32;
        msg.xclient.data.l[0] = (long)wm_delete_window;
        msg.xclient.data.l[1] = CurrentTime;

        XSendEvent(dpy, subwin, False, NoEventMask, &msg);
    }
    else
    {
        XDestroyWindow(dpy, subwin);
    }

    Window locclient[MAXENTRY];
    unsigned int locclientLen = 0;

    clientInMon(locclient, &locclientLen, *selmon);

    int idxCurrClient = 0;

    for(unsigned int i = 0; i < locclientLen; i++)
    {
        if(locclient[i] != subwin) 
        {
            idxCurrClient = i;
            break;
        }
    }

    if(locclientLen > 1) XSetInputFocus(dpy, locclient[idxCurrClient], RevertToPointerRoot, CurrentTime);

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
    for (unsigned int i = 0; i < clientLen; i++)
        if (client[i] == w) return true;
    return false;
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

                if (isClient(cr->window) && mode != FLOATING)
                {
                    XWindowAttributes a;
                    if (XGetWindowAttributes(dpy, cr->window, &a))
                    {
                        XConfigureEvent ce = {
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
                    XWindowChanges wc = {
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
                    insertClient(client, &clientLen, ev.xmap.window);

                    if(selmon)
                    {
                        XMoveWindow(dpy, ev.xmap.window, selmon->x + pad, selmon->y + hpad);
                    }
                    XSetInputFocus(dpy, ev.xmap.window, RevertToPointerRoot, CurrentTime);

                    if (mode == TILE || mode == 0) tile(NULL);
                    else if (mode == MONOCLE) monocle(NULL);
                }
                /* fall through */
            }
            break;

        case UnmapNotify:
        case DestroyNotify:
            removeClient(client, &clientLen, ev.xdestroywindow.window);

            if (mode == TILE || mode == 0) tile(NULL);
            else if (mode == MONOCLE) monocle(NULL);

            break;
    }
}

int main(void)
{
    XWindowAttributes attr;

    XButtonEvent start;
    XEvent ev;

    if(!(dpy = XOpenDisplay(0x0))) return 1;

    XSetErrorHandler(handleXError);
    XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureRedirectMask | SubstructureNotifyMask);
    //XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureNotifyMask);
    XSync(dpy, False);

    signal(SIGCHLD, SIG_IGN);

    struct keyb keybs[] = 
    {
        { XKeysymToKeycode(dpy, XStringToKeysym("q")), MODMASK|ShiftMask, closeWin, { .win = None, .av = NULL } },
        { XKeysymToKeycode(dpy, XStringToKeysym("f")), MODMASK, monocle, { .win = None, .av = NULL } },

        { XKeysymToKeycode(dpy, XStringToKeysym("d")), MODMASK, spawn, 
            { .win = None, .av = (char *[]){"dmenu_run", NULL} } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("Return")), MODMASK, spawn, 
            { .win = None, .av = (char *[]){"xterm", NULL} } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("t")), MODMASK, tile, 
            { .win = None, .av = NULL } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("j")), MODMASK, resize, 
            { .win = None, .av = NULL, .step = +30} 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("k")), MODMASK, resize, 
            { .win = None, .av = NULL, .step = -30} 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK, moveFocus, 
            { .win = None, .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK, moveFocus, 
            { .win = None, .av = NULL, .step = +1 } 
        },

        { XKeysymToKeycode(dpy, XStringToKeysym("h")), MODMASK|ShiftMask, moveClient, 
            { .win = None, .av = NULL, .step = -1 } 
        },
        { XKeysymToKeycode(dpy, XStringToKeysym("l")), MODMASK|ShiftMask, moveClient, 
            { .win = None, .av = NULL, .step = +1 } 
        },
    };

    int kblen = sizeof(keybs) / sizeof(struct keyb);

    //declaring keys due of the keybs declare
    for(int i = 0; i < kblen; i++)
    {
        XGrabKey(dpy, keybs[i].keycode, keybs[i].mask, DefaultRootWindow(dpy), True, GrabModeAsync, GrabModeAsync);
    }


    XGrabButton(dpy, 1, 0, DefaultRootWindow(dpy), True,
            ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);

    XGrabButton(dpy, 1, MODMASK, DefaultRootWindow(dpy), True,
            ButtonPressMask|ButtonReleaseMask|PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None);

    XGrabButton(dpy, 3, MODMASK, DefaultRootWindow(dpy), True,
            ButtonPressMask|ButtonReleaseMask|PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None);

    start.subwindow = None;

    scan(client, &clientLen);
    getMonitor(mon, &monLen);

    selmon = &mon[0];

    if (monLen > 0) 
    {
        Window locclient[MAXENTRY];
        unsigned int locclientLen = 0;
        clientInMon(locclient, &locclientLen, mon[0]);
        if (locclientLen > 0)
        {
            XSetInputFocus(dpy, locclient[0], RevertToPointerRoot, CurrentTime);
        }
    }
    else if (monLen == 0) 
    {
        mon[0] = (struct monit){ 0, 0, 0,
            DisplayWidth(dpy, DefaultScreen(dpy)),
            DisplayHeight(dpy, DefaultScreen(dpy)) };
        monLen = 1;
    }

    for(;;)
    {
        XNextEvent(dpy, &ev);

        manage(ev);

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
        else if(ev.type == ButtonPress)
        {
            if (ev.xbutton.subwindow != None)
            {

                updateSelmon();

                if (ev.xbutton.button == 1)
                {
                    XRaiseWindow(dpy, ev.xbutton.subwindow);
                    XSetInputFocus(dpy, ev.xbutton.subwindow, RevertToPointerRoot, ev.xbutton.time);
                }

                unsigned int cleanState = ev.xbutton.state & ~(Mod2Mask | LockMask);
                if (cleanState == MODMASK && (ev.xbutton.button == 1 || ev.xbutton.button == 3))
                {
                    XGetWindowAttributes(dpy, ev.xbutton.subwindow, &attr);
                    start = ev.xbutton;
                }
            }

            XAllowEvents(dpy, ReplayPointer, ev.xbutton.time);
        }
        else if(ev.type == MotionNotify && start.subwindow != None)
        {
            // difference against start cursor cordinate
            // calculate the new dimension, if we were pressing
            // button1 otherwise the new pose

            mode = FLOATING;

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

        //printf("\n\n");
        //for(unsigned int i = 0; i < clientLen; i++)
        //{
        //    if(client[i] == None) printf("null");
        //    else printf("%d\n", (int)client[i]);
        //}
        //printf("%d\n", clientLen);
        
        //printf("\n\n");
        //for(unsigned int i = 0; i < monLen; i++)
        //{
        //    printf("monitor con x(%d) y(%d), indice %d\n", mon[i].x, mon[i].y, i);
        //    printf("monitor con puntatore(%p), indice %d\n", &mon[i], i);
        //}
        //printf("%d\n", monLen);
        //printf("puntatore monitor attivo(%p)\n\n", selmon);

    }
}
