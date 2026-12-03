#include <stddef.h>
static int ds_x11_anchor = 0;
int ds_stub_anchor_fn(void) { return ds_x11_anchor; }
int XInitThreads(void) { return 1; }
void* XOpenDisplay(const char* name) { (void)name; return NULL; }
int XCloseDisplay(void* d) { (void)d; return 0; }
int XFlush(void* d) { (void)d; return 0; }
int XFree(void* p) { (void)p; return 0; }
int XPending(void* d) { (void)d; return 0; }
int XNextEvent(void* d, void* e) { (void)d; (void)e; return 0; }
unsigned long XInternAtom(void* d, const char* n, int o) { (void)d; (void)n; (void)o; return 0; }
unsigned long XCreateSimpleWindow(void* d, unsigned long p, int x, int y, unsigned int w, unsigned int h, unsigned int bw, unsigned long b, unsigned long bg) {
    (void)d;(void)p;(void)x;(void)y;(void)w;(void)h;(void)bw;(void)b;(void)bg; return 0;
}
int XDestroyWindow(void* d, unsigned long w) { (void)d; (void)w; return 0; }
int XChangeProperty(void* d, unsigned long w, unsigned long p, unsigned long t, int f, int m, const unsigned char* data, int n) {
    (void)d;(void)w;(void)p;(void)t;(void)f;(void)m;(void)data;(void)n; return 0;
}
int XDeleteProperty(void* d, unsigned long w, unsigned long p) { (void)d;(void)w;(void)p; return 0; }
int XGetWindowProperty(void* d, unsigned long w, unsigned long p, long lo, long ll, int del, unsigned long rt, void* at, void* af, void* ni, void* ba, void* prop) {
    (void)d;(void)w;(void)p;(void)lo;(void)ll;(void)del;(void)rt;(void)at;(void)af;(void)ni;(void)ba;(void)prop; return 1;
}
int XGetWindowAttributes(void* d, unsigned long w, void* attr) { (void)d;(void)w;(void)attr; return 0; }
void* XGetImage(void* d, unsigned long dr, int x, int y, unsigned int w, unsigned int h, unsigned long pm, int fmt) {
    (void)d;(void)dr;(void)x;(void)y;(void)w;(void)h;(void)pm;(void)fmt; return NULL;
}
unsigned long XGetSelectionOwner(void* d, unsigned long sel) { (void)d;(void)sel; return 0; }
int XSetSelectionOwner(void* d, unsigned long sel, unsigned long owner, unsigned long time) { (void)d;(void)sel;(void)owner;(void)time; return 0; }
int XConvertSelection(void* d, unsigned long sel, unsigned long tgt, unsigned long prop, unsigned long req, unsigned long time) {
    (void)d;(void)sel;(void)tgt;(void)prop;(void)req;(void)time; return 0;
}
int XSendEvent(void* d, unsigned long w, int p, long em, void* ev) { (void)d;(void)w;(void)p;(void)em;(void)ev; return 0; }
