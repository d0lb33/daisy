/* the page's side of the runtime (runtime/wasm/web_host.c) */
#pragma once
#include <stdint.h>
void web_title(const char *title);
int  web_ask(const char *title, const char *message, int choice);   /* waits for the answer; 1 = the first button */
void web_pointer(int held);                                          /* the program holds the pointer: the page may lock it */
void web_status(const char *what);
