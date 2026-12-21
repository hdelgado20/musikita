/*
 * Mi Album: reproductor de MP3 y WAV para Nintendo 3DS (libctru + NDSP + minimp3).
 * Las pistas van dentro del .3dsx (carpeta romfs/).
 * A: play/pausa   B: parar   Izq/Der: pista   Arr/Aba: volumen
 * L/R: -10 s/+10 s   SELECT: repetir album   START: salir
 * Pantalla inferior: toca una pista o los botones de abajo.
 */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

#include <3ds.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "album.h"

#define NBUF     8
#define CAP      1152                 /* frames maximos por buffer */
#define CAPBYTES (CAP * 2 * 2)        /* estereo 16 bits */
#define IBUF     16384                /* entrada MP3 */

enum { ST_STOP, ST_PLAY, ST_PAUSE };

typedef struct {
    FILE *f;
    int mp3, eof, srcEof, hasPend, pendN;
    u32 rate, ch, total, framesRead;     /* total en frames (estimado en MP3) */
    u32 dataStart, dataBytes, bytesLeft; /* WAV */
    u32 fsize, kbps, ilen, ipos;         /* MP3 */
    mp3dec_t dec;
    u8 ibuf[IBUF];
    s16 pend[MINIMP3_MAX_SAMPLES_PER_FRAME];
    u8 *mem;                             /* memoria lineal para NDSP */
    ndspWaveBuf wb[NBUF];
} Player;

static Player P = { .ch = 2, .rate = 32728 };
static PrintConsole top, bot;
static int cur = 0, state = ST_STOP, repeat = 0, vol = 6, dirty = 1;
static const char *msg = "";

/* Frames encolados que todavia no han sonado */
static u32 pending(void) {
    u32 n = 0;
    for (int i = 0; i < NBUF; i++)
        if (P.wb[i].status == NDSP_WBUF_QUEUED || P.wb[i].status == NDSP_WBUF_PLAYING)
            n += P.wb[i].nsamples;
    return n;
}

static u32 pos(void) { return P.framesRead - pending(); }

static void set_mix(void) {
    float v = vol / 10.0f, m[12] = { 0 };
    m[0] = v;                       /* entrada izquierda -> FL */
    if (P.ch == 1) m[1] = v;        /* mono -> FL y FR */
    else           m[5] = v;        /* entrada derecha -> FR */
    ndspChnSetMix(0, m);
}

static int is_mp3(const char *p) {
    size_t n = strlen(p);
    return n >= 4 && p[n - 4] == '.' && tolower((unsigned char)p[n - 3]) == 'm' &&
           tolower((unsigned char)p[n - 2]) == 'p' && p[n - 1] == '3';
}

/* WAV PCM 16 bits, mono o estereo. Deja el puntero al inicio de los datos */
static int wav_open(void) {
    u8 h[12], fm[16];
    u32 sz, bits = 0;
    if (fread(h, 1, 12, P.f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    while (fread(h, 1, 8, P.f) == 8) {
        sz = h[4] | h[5] << 8 | h[6] << 16 | (u32)h[7] << 24;
        if (!memcmp(h, "fmt ", 4)) {
            if (sz < 16 || fread(fm, 1, 16, P.f) != 16) return 0;
            P.ch   = fm[2] | fm[3] << 8;
            P.rate = fm[4] | fm[5] << 8 | fm[6] << 16 | (u32)fm[7] << 24;
            bits   = fm[14] | fm[15] << 8;
            fseek(P.f, sz - 16 + (sz & 1), SEEK_CUR);
        } else if (!memcmp(h, "data", 4)) {
            if (!P.ch || P.ch > 2 || !P.rate || bits != 16) return 0;
            P.dataStart = ftell(P.f);
            P.dataBytes = P.bytesLeft = sz;
            P.total = sz / (2 * P.ch);
            return 1;
        } else {
            fseek(P.f, sz + (sz & 1), SEEK_CUR);
        }
    }
    return 0;
}

/* Decodifica el siguiente frame MP3 en 'out'. Devuelve frames por canal, 0 = fin */
static u32 mp3_next(s16 *out) {
    for (;;) {
        mp3dec_frame_info_t info;
        int n = mp3dec_decode_frame(&P.dec, P.ibuf + P.ipos, (int)(P.ilen - P.ipos), out, &info);
        P.ipos += (u32)info.frame_bytes;
        if (n > 0) {
            P.rate = (u32)info.hz;
            P.ch = (u32)info.channels;
            P.kbps = (u32)info.bitrate_kbps;
            return (u32)n;
        }
        if (info.frame_bytes) continue;          /* junk o tag saltado: seguir */
        if (P.srcEof) return 0;
        u32 rest = P.ilen - P.ipos;              /* frame incompleto: rellenar */
        memmove(P.ibuf, P.ibuf + P.ipos, rest);
        size_t got = fread(P.ibuf + rest, 1, IBUF - rest, P.f);
        if (!got) P.srcEof = 1;
        P.ilen = rest + (u32)got;
        P.ipos = 0;
        if (!P.ilen) return 0;
    }
}

static int mp3_open(void) {
    fseek(P.f, 0, SEEK_END);
    P.fsize = (u32)ftell(P.f);
    fseek(P.f, 0, SEEK_SET);
    mp3dec_init(&P.dec);
    P.ilen = P.ipos = 0;
    P.pendN = (int)mp3_next(P.pend);         /* primer frame: da rate y canales */
    P.hasPend = P.pendN > 0;
    if (!P.hasPend) return 0;
    /* Duracion estimada a partir del tamano y el bitrate (exacta solo en CBR) */
    P.total = (u32)((u64)P.fsize * 8 * P.rate / ((u64)(P.kbps ? P.kbps : 128) * 1000));
    return 1;
}

/* Escribe hasta CAP frames en 'out' (PCM 16 bits intercalado). 0 = fin */
static u32 dec_read(s16 *out) {
    if (P.mp3) {
        if (P.hasPend) {
            u32 n = (u32)P.pendN;
            memcpy(out, P.pend, n * P.ch * sizeof(s16));
            P.hasPend = 0;
            return n;
        }
        return mp3_next(out);
    }
    u32 fb = 2 * P.ch, want = CAP * fb;
    if (want > P.bytesLeft) want = P.bytesLeft;
    want -= want % fb;
    u32 got = (u32)fread(out, 1, want, P.f);
    got -= got % fb;
    P.bytesLeft -= got;
    return got / fb;
}

static void track_close(void) {
    ndspChnWaveBufClear(0);
    for (int i = 0; i < NBUF; i++) P.wb[i].status = NDSP_WBUF_FREE;
    if (P.f) fclose(P.f);
    P.f = NULL;
    P.framesRead = 0;
    P.hasPend = 0;
}

static void fill(int i) {
    ndspWaveBuf *w = &P.wb[i];
    u32 n = dec_read((s16 *)w->data_vaddr);
    if (!n) { P.eof = 1; return; }
    w->nsamples = n;
    DSP_FlushDataCache(w->data_vaddr, n * 2 * P.ch);
    P.framesRead += n;
    ndspChnWaveBufAdd(0, w);
}

static void pump(void) {
    for (int i = 0; i < NBUF && !P.eof; i++)
        if (P.wb[i].status == NDSP_WBUF_FREE || P.wb[i].status == NDSP_WBUF_DONE) fill(i);
}

static void play_track(int idx) {
    char path[160];
    track_close();
    cur = idx;
    dirty = 1;
    snprintf(path, sizeof path, "%s%s", ALBUM_DIR, TRACKS[idx].file);
    P.f = fopen(path, "rb");
    P.mp3 = is_mp3(path);
    P.eof = P.srcEof = 0;
    if (!P.f || !(P.mp3 ? mp3_open() : wav_open())) {
        track_close();
        state = ST_STOP;
        msg = "Error: no se pudo leer la pista";
        return;
    }
    msg = "";
    ndspChnSetFormat(0, P.ch == 2 ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
    ndspChnSetRate(0, (float)P.rate);
    set_mix();
    pump();
    ndspChnSetPaused(0, false);
    state = ST_PLAY;
}

static void toggle(void) {
    if (state == ST_PLAY)       { state = ST_PAUSE; ndspChnSetPaused(0, true); }
    else if (state == ST_PAUSE) { state = ST_PLAY;  ndspChnSetPaused(0, false); }
    else play_track(cur);
    dirty = 1;
}

static void stop(void) {
    track_close();
    state = ST_STOP;
    dirty = 1;
}

static void step(int d) {
    int n = cur + d;
    if (repeat) n = (n + NUM_TRACKS) % NUM_TRACKS;
    if (n < 0 || n >= NUM_TRACKS) return;
    if (state == ST_STOP) cur = n;
    else play_track(n);
    dirty = 1;
}

static void track_ended(void) {
    if (cur + 1 < NUM_TRACKS) play_track(cur + 1);
    else if (repeat) play_track(0);
    else stop();
}

static void seek(int sec) {
    if (state == ST_STOP || !P.total) return;
    u32 fb = 2 * P.ch;
    s32 t = (s32)pos() + sec * (s32)P.rate;
    if (t < 0) t = 0;
    if ((u32)t > P.total) t = (s32)P.total;
    u32 f = (u32)t;
    ndspChnWaveBufClear(0);
    for (int i = 0; i < NBUF; i++) P.wb[i].status = NDSP_WBUF_FREE;
    if (P.mp3) {
        fseek(P.f, (long)((u64)P.fsize * f / P.total), SEEK_SET);
        mp3dec_init(&P.dec);
        P.ilen = P.ipos = 0;
        P.srcEof = P.hasPend = 0;
    } else {
        fseek(P.f, (long)(P.dataStart + f * fb), SEEK_SET);
        P.bytesLeft = P.dataBytes - f * fb;
    }
    P.framesRead = f;
    P.eof = 0;
    pump();
    dirty = 1;
}

static void vadj(int d) {
    if (vol + d < 0 || vol + d > 10) return;
    vol += d;
    set_mix();
    dirty = 1;
}

static void on_touch(void) {
    touchPosition t;
    hidTouchRead(&t);
    int row = t.py / 8;                  /* filas de 8 px en la pantalla inferior */
    if (row >= 3 && row < 3 + NUM_TRACKS) play_track(row - 3);
    else if (row == 26) {
        if (t.px < 107)      step(-1);
        else if (t.px < 213) toggle();
        else                 step(1);
    }
}

static void draw_top(u32 p) {
    u32 ts = P.total / P.rate, s = p / P.rate;
    if (s > ts) s = ts;
    u32 filled = P.total ? (u32)((u64)p * 40 / P.total) : 0;
    if (filled > 40) filled = 40;
    consoleSelect(&top);
    consoleClear();
    printf("\x1b[2;4H%s", ALBUM_TITLE);
    printf("\x1b[3;4H%s", ALBUM_ARTIST);
    printf("\x1b[5;4H%s", state == ST_PLAY ? "> Reproduciendo" : state == ST_PAUSE ? "|| En pausa" : "[] Parado");
    printf("\x1b[6;4H%02d. %.38s", cur + 1, TRACKS[cur].title);
    printf("\x1b[8;4H%02u:%02u / %02u:%02u",
           (unsigned)(s / 60), (unsigned)(s % 60), (unsigned)(ts / 60), (unsigned)(ts % 60));
    printf("\x1b[9;4H[");
    for (u32 i = 0; i < 40; i++) putchar(i < filled ? '#' : '-');
    printf("]");
    printf("\x1b[11;4HVolumen %2d/10   Repetir album: %s", vol, repeat ? "SI" : "NO");
    printf("\x1b[13;4HA: Play/Pausa    B: Parar");
    printf("\x1b[14;4HIzq/Der: pista anterior/siguiente");
    printf("\x1b[15;4HArriba/Abajo: volumen");
    printf("\x1b[16;4HL/R: -10 s / +10 s    SELECT: repetir");
    printf("\x1b[17;4HSTART: salir");
    printf("\x1b[27;4H%s", msg);
}

static void draw_bottom(void) {
    consoleSelect(&bot);
    consoleClear();
    printf("\x1b[1;3H%.34s", ALBUM_TITLE);
    for (int i = 0; i < NUM_TRACKS; i++)
        printf("\x1b[%d;2H%c %02d %.28s", i + 4, i == cur ? '>' : ' ', i + 1, TRACKS[i].title);
    printf("\x1b[27;3H[ << ]\x1b[27;16H[ PLAY ]\x1b[27;30H[ >> ]");
}

int main(void) {
    gfxInitDefault();
    fsInit();
    romfsInit();
    consoleInit(GFX_TOP, &top);
    consoleInit(GFX_BOTTOM, &bot);

    ndspInit();
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    P.mem = linearMemAlign(NBUF * CAPBYTES, 0x80);
    for (int i = 0; i < NBUF; i++) P.wb[i].data_vaddr = P.mem + i * CAPBYTES;

    int lastSec = -1;
    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();

        if (down & KEY_START) break;
        if (down & KEY_TOUCH) on_touch();
        if (down & KEY_A) toggle();
        if (down & KEY_B) stop();
        if (down & KEY_LEFT) step(-1);
        if (down & KEY_RIGHT) step(1);
        if (down & KEY_UP) vadj(1);
        if (down & KEY_DOWN) vadj(-1);
        if (down & KEY_L) seek(-10);
        if (down & KEY_R) seek(10);
        if (down & KEY_SELECT) { repeat = !repeat; dirty = 1; }

        if (state == ST_PLAY) {
            pump();
            if (P.eof && pending() == 0) track_ended();
        }

        u32 p = pos();
        if (dirty) draw_bottom();
        if (dirty || (int)(p / P.rate) != lastSec) {
            draw_top(p);
            lastSec = (int)(p / P.rate);
        }
        dirty = 0;

        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    track_close();
    ndspExit();
    linearFree(P.mem);
    romfsExit();
    fsExit();
    gfxExit();
    return 0;
}
