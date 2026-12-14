/* Gemini over a USB-only link. UI and packet state are serialized by the UI lock. */
#include "chat.h"
#include "shell.h"
#include "theme.h"
#include "pip.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdatomic.h>

#define DRAFT 512
#define REPLY 4096
#define SAMPLES (16000 * 10)
#define BLUE 0xa3c9ff
#define WHITE 0xf1f4ff
#define DIM 0xa1adbf
#define CARD 0x18202d
#define INK 0x0d1524
#define FONT themes[TH_APPLE].small
#define TITLE themes[TH_APPLE].body

typedef struct {
    char text[DRAFT], history[8192], reply[REPLY], words[3][64], note[96];
    lv_obj_t *screen, *line, *status;
    lv_timer_t *timer;
    lv_point_precise_t pts[128];
    uint8_t xy[256];
    int16_t *audio;
    int samples, n, layout, received, length, start, scroll;
    bool keys, dirty, online, confirm, fresh;
    char kind;
    uint32_t sent, press;
    lv_point_t first;
} chat_t;
static chat_t *c;
static uint32_t heartbeat, seq;
static bool paired;
static atomic_bool recording;
static bool online(void) { return paired && lv_tick_elaps(heartbeat) < 4000; }
bool chat_recording(void) { return atomic_load(&recording); }
const char *chat_draft(void) { return c ? c->text : ""; }

static void note(const char *msg)
{
    snprintf(c->note, sizeof c->note, "%.95s", msg);
    c->dirty = true;
}

static void cancel_recording(void)
{
    atomic_store(&recording, false);
    free(c->audio);
    c->audio = NULL;
    c->samples = 0;
}

static void request(char kind, int len)
{
    if (!online()) { cancel_recording(); note("Запусти чат на ПК"); return; }
    if (kind != 'V' && !++seq) ++seq;
    c->sent = lv_tick_get();
    c->length = len;
    c->kind = kind;
    c->received = 0;
    note(kind == 'Q' ? "Gemini отвечает..." : kind == 'V' ? "Распознаю речь..." : "Подбираю слово...");
}

static void append(const char *word, bool space)
{
    size_t n = strlen(c->text), l = strlen(word);
    bool sep = space && n && c->text[n-1] != ' ';
    if (n + sep + l >= DRAFT) { note("Текст не помещается"); return; }
    if (sep) c->text[n++] = ' ';
    memcpy(c->text+n, word, l+1);
    c->words[0][0] = 0;
    note("");
}

static void finish(char kind, bool ok)
{
    c->kind = 0;
    cancel_recording();
    c->reply[c->received] = 0;
    if (!ok) { note(c->reply[0] ? c->reply : "Нет ответа от ПК"); return; }
    note("");
    if (kind == 'Q') {
        size_t used = strlen(c->history);
        if (used + strlen(c->text) + c->received + 48 >= sizeof c->history) used = 0;
        c->start = used;
        snprintf(c->history+used, sizeof c->history-used, "Ты\n%s\n\nGemini\n%s\n\n", c->text, c->reply);
        c->text[0] = 0;
        c->keys = c->fresh = false;
        c->scroll = -1;
    } else if (kind == 'V') {
        if (c->reply[0]) { append(c->reply, true); c->keys = true; }
        else note("Речь не разобрана");
    } else {
        memset(c->words, 0, sizeof c->words);
        char *save = NULL, *word = strtok_r(c->reply, "|", &save);
        for (int i = 0; i < 3 && word; i++, word = strtok_r(NULL, "|", &save))
            if (strlen(word)<sizeof c->words[i]) strcpy(c->words[i],word);
        if (!c->words[0][0]) note("Попробуй ещё раз");
    }
}

/* S polls the growing PCM buffer while the key is held. A is provisional,
   Z marks release, even if the last samples have already been read.
   T uses the same encoder with a deterministic pattern, never the microphone. */
static void audio_packet(char *out, size_t cap, const uint8_t *pcm, unsigned size,
                         unsigned id, unsigned at, char kind)
{
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (at > size || cap < 64) return;
    unsigned end = size-at > 1152 ? at+1152 : size;
    size_t n = snprintf(out,cap,"@G %u %c %u %u 0 ",id,kind,size,at);
    if (n + 4*((end-at+2)/3) + 3 > cap) return;
    if (at == end) out[n++]='-';
    while (at < end) {
        unsigned left=end-at, x=0;
        for (int j=0;j<3;j++) {
            x <<= 8;
            if (at<end) {
                x |= pcm ? pcm[at] : (uint8_t)at;
                at++;
            }
        }
        out[n++]=digits[x>>18];
        out[n++]=digits[(x>>12)&63];
        out[n++]=left<2 ? '=' : digits[(x>>6)&63];
        out[n++]=left<3 ? '=' : digits[x&63];
    }
    out[n++]='\n';
    out[n]=0;
}

/* P = poll/read by byte offset. D = response block, F/E = done/error.
   Only the USB reader calls this, never BLE. No arbitrary commands in replies. */
void chat_usb(const char *s, char *out, size_t cap)
{
    unsigned id = 0, at = 0;
    char op = 0;
    int skip = 0;
    *out = 0;
    if (sscanf(s, "%c %u %u %n", &op, &id, &at, &skip) != 3 || !skip) return;
    heartbeat = lv_tick_get();
    paired = true;
    if (op == 'H') {
        snprintf(out,cap,"@H %u %d %d\n",id,c && c->screen != NULL,c && c->keys);
        return;
    }
    if (op == 'T') {
        audio_packet(out,cap,NULL,SAMPLES*2,id,at,'Z');
        return;
    }
    if (op == 'S') {
        bool live = chat_recording();
        if (c && (live || c->kind=='V')) {
            audio_packet(out,cap,(const uint8_t *)c->audio,c->samples*2,
                         seq,id == seq ? at : 0,live ? 'A' : 'Z');
            return;
        }
        op = 'P';
    }
    if (!c || !c->kind) {
        if (op == 'P') snprintf(out,cap,"@G idle\n");
        return;
    }
    if (op == 'P') {
        if (id != seq || at >= (unsigned)c->length) at = 0;
        const uint8_t *data = c->kind == 'V' ? (const uint8_t *)c->audio :
                              c->kind == 'Q' ? (const uint8_t *)c->text : c->xy;
        if (cap > 976) cap = 976; /* legacy text frames */
        int n = snprintf(out,cap,"@G %u %c %d %u %d ",(unsigned)seq,c->kind,c->length,at,c->fresh);
        const char *hex = "0123456789abcdef";
        while (at < (unsigned)c->length && n+4 < (int)cap) {
            uint8_t b = data[at++];
            out[n++] = hex[b>>4]; out[n++] = hex[b&15];
        }
        out[n++] = '\n'; out[n] = 0;
    } else if (seq == id) {
        if (op == 'D' && at == (unsigned)c->received) {
            const char *p = s+skip;
            while (*p && p[1] && c->received < REPLY-1) {
                unsigned v;
                if (sscanf(p,"%2x",&v) != 1 || !v) break;
                c->reply[c->received++] = (char)v;
                p += 2;
            }
        }
        if ((op == 'F' || op == 'E') && at == (unsigned)c->received) finish(c->kind, op == 'F');
        snprintf(out,cap,"@A %u %d\n",id,c->received);
    }
}

void chat_audio(const int16_t *pcm, int n)
{
    if (!chat_recording()) return;
    if (n > SAMPLES-c->samples) n = SAMPLES-c->samples;
    memcpy(c->audio+c->samples, pcm, n*sizeof(int16_t));
    c->samples += n;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, int x, int y, int w, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l,FONT,0);
    lv_obj_set_style_text_color(l,lv_color_hex(color),0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_width(l,w);
    lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
    lv_label_set_text(l,text);
    lv_obj_set_pos(l,x,y);
    lv_obj_remove_flag(l,LV_OBJ_FLAG_CLICKABLE);
    return l;
}

enum { EDIT=1, SEND, BACK, LANG, NUM, SPACE, DEL, RESET, READY, PICK=20 };
static void action(lv_event_t *e)
{
    int key = (int)(intptr_t)lv_event_get_user_data(e);
    if (key == BACK) { shell_home(); return; }
    if (c->kind || chat_recording()) return;
    if (key == RESET && !c->confirm) { c->confirm = true; note("Ещё раз для нового чата"); return; }
    c->confirm = false;
    note("");
    if (key >= PICK) { append(c->words[key-PICK],true); return; }
    c->words[0][0] = 0;
    switch (key) {
    case RESET: c->keys=true; c->history[0]=c->text[0]=0; c->fresh=true; c->scroll=0; break;
    case EDIT: c->keys=true; break;
    case READY: c->keys=false; break;
    case LANG: c->layout = c->layout == 0 ? 1 : 0; break;
    case NUM: c->layout = c->layout == 2 ? 0 : 2; break;
    case SPACE: append(" ",false); break;
    case DEL: {
        size_t n=strlen(c->text);
        if (n) {
            do n--; while (n && (c->text[n] & 0xc0) == 0x80);
            c->text[n]=0;
        }
        break;
    }
    case SEND:
        if (c->text[strspn(c->text," ")]) request('Q',(int)strlen(c->text));
        else note("Сначала введи текст");
        break;
    }
}

static lv_obj_t *button(const char *txt, int x, int y, int w, int key, bool primary)
{
    lv_obj_t *o = th_box(c->screen,x,y,w,44,22,primary ? BLUE : CARD);
    lv_obj_remove_flag(o,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o,LV_OBJ_FLAG_CLICKABLE);
    label(o,txt,0,9,w,primary ? INK : WHITE);
    if (key) lv_obj_add_event_cb(o,action,LV_EVENT_CLICKED,(void *)(intptr_t)key);
    return o;
}

static void voice(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED && !c->kind && !chat_recording()) {
        if (!online()) { note("Запусти чат на ПК"); return; }
        c->audio = malloc(SAMPLES*sizeof(int16_t));
        if (!c->audio) { note("Не хватает памяти"); return; }
        c->press = lv_tick_get();
        c->samples = 0;
        if (!++seq) ++seq; /* one id from the first samples to release */
        atomic_store(&recording,true);
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && chat_recording()) {
        atomic_store(&recording,false);
        if (code == LV_EVENT_RELEASED && c->samples >= 4000) request('V',c->samples*2);
        else { cancel_recording(); note("Удерживай для записи"); }
    }
}

static const char *const layouts[][3]={
    {"йцукенгшщзхъ","фывапролджэ","ячсмитьбюё"},
    {"qwertyuiop","asdfghjkl","zxcvbnm"},
    {"1234567890","-+*/=()@#","?!.,:;_%"}
};
static void keyboard(lv_event_t *e)
{
    if (c->kind) return;
    lv_event_code_t code=lv_event_get_code(e);
    if (code!=LV_EVENT_PRESSED && code!=LV_EVENT_PRESSING && code!=LV_EVENT_RELEASED) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(),&p);
    if (code==LV_EVENT_PRESSED) {
        c->first=p;
        c->n=0;
    } else if (code==LV_EVENT_RELEASED) {
        if (c->n < 1) return;
        if (c->layout!=2 && c->n>=3) {
            request(c->layout ? 'L' : 'R',c->n*2);
        } else {
            int row=(c->first.y-157)/54;
            if (row<0 || row>2) return;
            const char *keys=layouts[c->layout][row];
            int bytes=c->layout ? 1 : 2, count=strlen(keys)/bytes;
            int x=c->first.x - (233-count*18);
            if (x>=0 && x<count*36) {
                char ch[3]={0};
                memcpy(ch,keys+x/36*bytes,bytes);
                append(ch,false);
            }
        }
        return;
    } else if (code!=LV_EVENT_PRESSING) return;
    if (c->n && abs(p.x-(int)c->pts[c->n-1].x)+abs(p.y-(int)c->pts[c->n-1].y)<12) return;
    int i = c->n<128 ? c->n++ : 127;
    c->pts[i]=(lv_point_precise_t){p.x,p.y};
    c->xy[2*i]=p.x/2; c->xy[2*i+1]=p.y/2;
    if (i) lv_line_set_points(c->line,c->pts,c->n);
}

static void draw(void)
{
    lv_obj_t *s=c->screen;
    lv_obj_clean(s);
    c->dirty=false;
    c->online=online();
    const char *status=c->note[0] ? c->note : c->online ? "" : "Нет связи с ПК";
    if (c->keys) {
        button(*c->history ? "Диалог" : "Назад",165,14,136,*c->history ? READY : BACK,false);
        const char *tail=c->text;
        while (strlen(tail)>27) { tail++; while ((*tail & 0xc0)==0x80) tail++; }
        label(s,*tail ? tail : "Спроси Gemini",70,63,326,*tail ? WHITE : DIM);
        if (c->words[0][0] && !chat_recording()) {
            for(int i=0;i<3;i++) if (c->words[i][0])
                button(c->words[i],53+i*121,103,116,PICK+i,i==0);
        }
        c->status=label(s,c->words[0][0] ? "" : *status ? status : "Веди пальцем по буквам",52,109,362,BLUE);
        for (int j=0;j<3;j++) {
            const char *keys=layouts[c->layout][j];
            int bytes=c->layout ? 1 : 2, count=strlen(keys)/bytes;
            for (int i=0; i<count; i++) {
                char ch[3]={0};
                memcpy(ch,keys+i*bytes,bytes);
                int x=233-count*18+i*36;
                th_box(s,x+1,159+j*54,34,50,10,CARD);
                label(s,ch,x,169+j*54,36,WHITE);
            }
        }
        c->line=lv_line_create(s);
        lv_obj_set_style_line_color(c->line,lv_color_hex(BLUE),0);
        lv_obj_set_style_line_width(c->line,5,0);
        lv_obj_set_style_line_rounded(c->line,true,0);
        lv_obj_set_style_line_opa(c->line,LV_OPA_70,0);
        lv_obj_t *touch=th_box(s,16,157,434,162,0,0);
        lv_obj_set_style_bg_opa(touch,LV_OPA_TRANSP,0);
        lv_obj_remove_flag(touch,LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(touch,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_add_event_cb(touch,keyboard,LV_EVENT_ALL,NULL);
        button(c->layout==0?"EN":"РУ",55,327,68,LANG,false);
        button(c->layout==2?"АБВ":"123",128,327,70,NUM,false);
        button("Пробел",203,327,113,SPACE,false);
        button("<",321,327,85,DEL,false);
        lv_obj_t *mic=button("Голос",102,378,105,0,false);
        lv_obj_add_event_cb(mic,voice,LV_EVENT_ALL,NULL);
        button("Отправить",213,378,151,SEND,true);
    } else {
        lv_obj_t *t=label(s,"Gemini",112,19,242,WHITE);
        lv_obj_set_style_text_font(t,TITLE,0);
        button("Назад",98,61,126,BACK,false);
        button(c->confirm?"Сбросить":"Новый",241,61,126,RESET,false);
        if (*c->history) {
            lv_obj_t *view=th_box(s,49,115,368,176,14,INK);
            lv_obj_add_flag(view,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_scroll_dir(view,LV_DIR_VER);
            int y=8;
            for (int k=0;k<2;k++) {
                char save=c->history[c->start];
                if (!k) c->history[c->start]=0;
                const char *txt=c->history+(k?c->start:0);
                if (*txt) {
                    lv_obj_t *l=label(view,txt,15,y,338,k?WHITE:DIM);
                    lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
                    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_LEFT,0);
                    lv_obj_update_layout(l);
                    if (k && c->scroll<0) c->scroll=y-8;
                    y+=lv_obj_get_height(l);
                }
                c->history[c->start]=save;
            }
            lv_obj_update_layout(view);
            lv_obj_scroll_to_y(view,c->scroll,LV_ANIM_OFF);
        } else {
            label(s,"О чём спросим?",50,149,366,WHITE);
            label(s,"Напиши или удерживай",40,198,386,DIM);
            label(s,"кнопку «Голос»",40,226,386,DIM);
        }
        c->status=label(s,*status ? status : *c->text ? c->text : c->online ? "ПК подключён" : "",52,299,362,BLUE);
        button(*c->text ? "Изменить" : "Текст",76,334,152,EDIT,false);
        lv_obj_t *b=button("Голос",238,334,152,0,true);
        lv_obj_add_event_cb(b,voice,LV_EVENT_ALL,NULL);
        if (*c->text) button("Отправить",151,385,164,SEND,true);
    }
}

static void tick(lv_timer_t *timer)
{
    (void)timer;
    if (chat_recording()) {
        unsigned sec=lv_tick_elaps(c->press)/1000;
        if (sec>=10) {
            atomic_store(&recording,false);
            if (c->samples>=4000) request('V',c->samples*2);
            else { cancel_recording(); note("Нет звука"); }
        } else lv_label_set_text_fmt(c->status,"Запись   %u / 10 с",sec);
        return;
    }
    if (c->kind && lv_tick_elaps(c->sent)> (c->kind=='Q' ? 240000u : 45000u)) {
        cancel_recording();
        c->kind=0;
        note("Таймаут. Проверь ПК");
    }
    if (!c->online && online() && !strcmp(c->note,"Запусти чат на ПК")) c->note[0]=0;
    if (c->dirty || (!c->kind && c->online!=online())) draw();
}

bool chat_pending(void) { return c && c->screen && (c->kind || chat_recording()); }

void chat_open(lv_obj_t *scr)
{
    if (!c) c=calloc(1,sizeof *c);
    if (!c) return;
    if (c->kind && lv_tick_elaps(c->sent)>240000) { cancel_recording(); c->kind=0; note("Проверь чат на ПК"); }
    c->screen=scr;
    c->keys = !*c->history || *c->text;
    c->confirm = false;
    if (!c->kind) c->note[0]=0;
    lv_obj_set_style_bg_color(scr,lv_color_black(),0);
    c->timer=lv_timer_create(tick,80,NULL);
    draw();
}
void chat_close(void)
{
    if (!c) return;
    if (chat_recording()) cancel_recording();
    if (c->kind && c->kind!='Q') { c->kind=0; cancel_recording(); note(""); }
    if (c->timer) lv_timer_delete(c->timer);
    c->timer=NULL;
    c->screen=NULL;
}
bool chat_button(int id)
{
    if (c && c->keys && *c->history) { c->keys=false; c->dirty=true; }
    else if (c && id==PIP_BTN_PWR) { c->keys=true; c->dirty=true; }
    else shell_home();
    return true;
}
