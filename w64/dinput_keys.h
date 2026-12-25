/* The keys of a DirectInput keyboard and their names, for the 32-bit runtime (runtime/client_misc.c) and the 64-bit one
   (dinput.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* US enhanced keyboard. The DirectInput instance is the scan code, including
   the high bit for extended keys. Mouse button instances start over at zero. */
static const uint8_t di_keys[] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,
    33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,
    63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,87,88,
    0x9c,0x9d,0xb5,0xb7,0xb8,0xc5,0xc7,0xc8,0xc9,0xcb,0xcd,0xcf,0xd0,0xd1,0xd2,0xd3,0xdb,0xdc,0xdd
};
/* The names Windows has for them. Games show these on the screen. */
static const char *di_key_name(unsigned scan) {
    static const char *const low[] = {[1]="Esc","1","2","3","4","5","6","7","8","9","0","-","=","Backspace","Tab",
        "Q","W","E","R","T","Y","U","I","O","P","[","]","Enter","Ctrl","A","S","D","F","G","H","J","K","L",";","'","`","Shift","\\",
        "Z","X","C","V","B","N","M",",",".","/","Right Shift","Num *","Alt","Space","Caps Lock",
        "F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","Num Lock","Scroll Lock","Num 7","Num 8","Num 9","Num -",
        "Num 4","Num 5","Num 6","Num +","Num 1","Num 2","Num 3","Num 0","Num Del",[0x57]="F11","F12"};
    static const struct { uint8_t scan; const char *name; } high[] = {{0x9c,"Num Enter"},{0x9d,"Right Ctrl"},{0xb5,"Num /"},
        {0xb7,"Prnt Scrn"},{0xb8,"Right Alt"},{0xc5,"Pause"},{0xc7,"Home"},{0xc8,"Up"},{0xc9,"Page Up"},{0xcb,"Left"},{0xcd,"Right"},
        {0xcf,"End"},{0xd0,"Down"},{0xd1,"Page Down"},{0xd2,"Insert"},{0xd3,"Delete"},{0xdb,"Left Windows"},{0xdc,"Right Windows"},
        {0xdd,"Application"}};
    if (scan < sizeof low / sizeof *low) return low[scan];
    for (unsigned i = 0; i < sizeof high / sizeof *high; i++) if (high[i].scan == scan) return high[i].name;
    return NULL;
}
