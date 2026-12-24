/* The app around a game that does not run on a Mac: a web page (runtime/wasm) or an Android app (runtime/android). */
#pragma once
#include <stdint.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define FROM_HOST EMSCRIPTEN_KEEPALIVE
#else
#define FROM_HOST __attribute__((visibility("default")))
#endif
/* what the runtime asks of it */
void host_title(const char *title);
int  host_ask(const char *title, const char *message, int choice);   /* waits for the answer; 1 = the first button */
void host_pointer(int held);                                          /* the program holds the pointer: the page may lock it */
void host_status(const char *what);
enum { GL_S3TC = 2, GL_ANISO = 4, GL_FLOATS = 8, GL_CLAMP = 16, GL_FLOAT_LINEAR = 32 };     /* what the context can do besides OpenGL ES 3.0 */
int  host_gl_open(int w, int h);                                      /* a context on this thread; 1 and what it can do, or 0 */
void host_gl_size(int w, int h);
int host_gl_take(void);                                            /* this thread draws from here on; 0: it cannot. Quick when it already does */
void host_gl_give(int only_if_asked);                              /* another thread may; if asked: or while two take turns */                                      /* of the frames from now on */
double host_gl_show(void);                                            /* shows what is in framebuffer 0; the seconds it waited for the screen */
/* what it calls when things happen (user32.c) */
void host_key(int vk, int scan, int down, int ch);
void host_mouse(int what, double x, double y);
void host_turn(double dx, double dy);
void host_wheel(int d);
int  host_width(void);
int  host_height(void);
void host_release_all(void);
