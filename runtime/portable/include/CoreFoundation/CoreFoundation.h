#pragma once
#include "../../host64.h"
#define kCFRunLoopDefaultMode 0
#define CFRunLoopRunInMode(m, s, o) ((void)0)       /* the program is never on the app's own thread */
