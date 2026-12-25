/* Win32 RAWMOUSE records have a 16 byte header in PE32, even on ARM64.
   The sequence identifies stale handles after a ring slot is reused. */
typedef struct { uint32_t seq, data[10]; } MousePacket;
static MousePacket raw_mouse[1024];
static uint32_t raw_seq, raw_target, raw_flags;
static bool raw_enabled;
static uint32_t cursorShape=0x30000+32512;
static uint32_t pointerWindow;
/* ShowCursor(FALSE) and SetCursor(NULL) both take the pointer off the screen, with or without raw input. */
static bool cursorHidden(int32_t shown) { return shown < 0 || !cursorShape; }
/* Whether movement leaves the game's cursor where it is. A program can register raw input and still turn its view by how far
   the cursor got from where it last put it (Source with m_rawinput 0), so one that keeps putting it back sees it move. */
static bool cursorStays(bool point, int putBack) { return point || (raw_enabled && !cursorShape && putBack < 4); }
static void requestMouseMode(void);
static void mousePacket(uint32_t window,int dx,int dy,uint16_t buttons,int16_t wheel) {
    if (!dx && !dy && !buttons) return;
    pthread_mutex_lock(&g_qlock);
    if (!raw_enabled) { pthread_mutex_unlock(&g_qlock); return; }
    uint32_t seq=++raw_seq;
    if (!seq) seq=++raw_seq;
    raw_mouse[seq%1024]=(MousePacket){seq,{0,40,1,0,0,buttons|((uint32_t)(uint16_t)wheel<<16),0,(uint32_t)dx,(uint32_t)dy,0}};
    GuestMessage msg={.window=raw_target?raw_target:window,.message=0xff,.lparam=seq,.x=g_cursor_x,.y=g_cursor_y};
    pthread_mutex_unlock(&g_qlock);
    postMessage(msg);
}
NATIVE(user32, RegisterRawInputDevices, 3) {
    if (!a[0] || !a[1] || a[1]>128 || a[2]!=12) {set_last_error(87);return 0;}
    uint32_t target=0, flags=0;
    for(uint32_t i=0;i<a[1];i++){
        uint32_t d[3];memcpy(d,P(a[0]+12*i),12);
        if(d[0]!=0x00020001u || ((d[1]&1) && d[2]) || ((d[1]&0x100) && !d[2])) {set_last_error(87);return 0;}
        flags=d[1];target=d[2];
    }
    pthread_mutex_lock(&g_qlock);
    raw_enabled=!(flags&1);raw_target=target;raw_flags=flags;
    pthread_mutex_unlock(&g_qlock);
    if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: register flags=%#x target=%#x\n",flags,target);
    requestMouseMode();
    return 1;
}
NATIVE(user32, GetRawInputData, 5) {
    uint32_t need=a[1]==0x10000005u?16:a[1]==0x10000003u?40:0;
    if(!need || a[4]!=16 || !a[3]) {set_last_error(87);return UINT32_MAX;}
    pthread_mutex_lock(&g_qlock);
    MousePacket packet=raw_mouse[a[0]%1024];
    pthread_mutex_unlock(&g_qlock);
    if (!a[0] || packet.seq!=a[0]) {set_last_error(6);return UINT32_MAX;}
    uint32_t cap=0;
    if (a[2]) memcpy(&cap,P(a[3]),4);
    memcpy(P(a[3]),&need,4);
    if (!a[2]) return 0;
    if (cap<need) {set_last_error(122);return UINT32_MAX;}
    memcpy(P(a[2]),packet.data,need);
    if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: read %u dx=%d dy=%d buttons=%u\n",need,(int32_t)packet.data[7],(int32_t)packet.data[8],packet.data[5]);
    return need;
}
