// SPDX-License-Identifier: GPL-3.0-only
#include "words.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TYPE, GROUP, DELETE_ONE, CLEAR, NEXT, SWITCH, MODE, SUBMIT, SPACE,
       LETTER, CHANGE_CASE, EXIT, SUFFIX, ENDING, COMPLETE };
enum { WEB_MS=850 };
enum { TOP=98, STEP=73, NUM_TOP=96, NUM_STEP=77, FOOT=404, WIDTH=410, HEIGHT=502 };
typedef struct dk_cap Cap;

static bool web(const dot_keyboard *k)
{
    return k->config.mode==DK_URL || k->config.mode==DK_SEARCH;
}

static bool numeric(const dot_keyboard *k)
{
    return k->config.mode!=DK_TEXT && k->config.mode!=DK_MESSAGE && !web(k);
}

static bool predictive(const dot_keyboard *k)
{
    if (k->config.mode!=DK_TEXT && k->config.mode!=DK_SEARCH) return false;
    for (int i=0;i<DK_LISTS;++i) {
        const dk_dictionary *d=k->config.lists[i];
        if (d && d->data) return true;
    }
    return false;
}

static int key_height(const dot_keyboard *k)
{
    if (predictive(k) && !k->endings) return web(k)?48:53;
    return web(k)?58:65;
}

static void cap(dot_keyboard *k,int row,int x,int width,int action,const char *label,int digit)
{
    int y=TOP+row*STEP+STEP/2;
    if (web(k)) y=row==0?55:row==5?445:183+(row-1)*65;
    else if (numeric(k)) y=row==4?443:NUM_TOP+row*NUM_STEP+NUM_STEP/2;
    if (predictive(k) && !k->endings) {
        if (web(k) && row>0 && row<5) y=232+(row-1)*52;
        if (!web(k) && row<4) y=185+row*59;
    }
    k->caps[k->count++]=(Cap){x,y,width,row,action,digit,label};
}

// Completion keys are appended so the indices of pending letters stay stable.
static void refresh(dot_keyboard *k)
{
    if (!predictive(k) || k->endings) return;
    char words[DK_SUGGESTIONS][DK_WORD_BYTES]={{0}};
    int n=k->symbols || k->layer>=NUMBERS?0:dk_complete(k,&k->word_start,words);
    if (!n && k->skip) {
        k->skip=0;
        if (!k->symbols && k->layer<NUMBERS) n=dk_complete(k,&k->word_start,words);
    }
    int base=k->count;
    while (base && k->caps[base-1].action==COMPLETE) --base;
    bool changed=k->count!=base+n;
    for (int i=0;i<n;++i) {
        if (strcmp(words[i],k->suggestions[i])) changed=true;
        strcpy(k->suggestions[i],words[i]);
        int x=205+(2*i-n+1)*180/n;
        k->caps[base+i]=(Cap){x,web(k)?180:126,360/n-4,web(k)?6:5,
                              COMPLETE,(uint8_t)i,k->suggestions[i]};
    }
    k->count=base+n;
    if (k->focus>=k->count) {
        k->focus=web(k)?3:0;
        k->column_x=k->caps[k->focus].x;
    }
    if (changed) ++k->revision;
}

static void letters(dot_keyboard *k,int first_row)
{
    bool message=k->config.mode==DK_MESSAGE;
    static const char *const rows[][3]={
        {"qwertyuiop","asdfghjkl","zxcvbnm"},
        {"QWERTYUIOP","ASDFGHJKL","ZXCVBNM"},
        {"1234567890","-_.:/?@&=","+%#!~()"}
    };
    int layer=web(k)?k->layer:UPPER;
    if (message && k->config.lowercase) layer=LOWER;
    for (int r=0;r<3;++r) {
        const char *row=rows[layer][r];
        int n=(int)strlen(row);
        if (message && r==2) cap(k,2,33,54,CHANGE_CASE,k->config.lowercase?"ABC":"abc",0);
        for (int i=0;i<n;++i) cap(k,r+first_row,205+40*i-20*(n-1),36,LETTER,row+i,0);
        if (message && r==2) cap(k,2,377,54,CLEAR,"Clear",0);
    }
}

static void web_layout(dot_keyboard *k)
{
    bool qwerty=k->config.qwerty, search=k->config.mode==DK_SEARCH;
    cap(k,0,76,60,EXIT,"Back",0);
    if (!k->endings) cap(k,0,205,182,search?SPACE:TYPE,search?"Space":"www.",0);
    cap(k,0,334,60,DELETE_ONE,"Delete",0);
    k->focus=k->count;
    if (k->endings) {
        static const char *const suffix[]={".com",".es",".org",".net",".io",".dev",".app",".co.uk",".eu",".de",".fr",".it"};
        for (int i=0;i<12;++i) cap(k,1+i/3,84+121*(i%3),116,ENDING,suffix[i],i);
        cap(k,5,205,202,EXIT,"Cancel",0);
        return;
    }
    if (qwerty) {
        letters(k,1);
        cap(k,4,54,75,CHANGE_CASE,k->layer==LOWER?"ABC":"abc",0);
        if (k->layer==NUMBERS) cap(k,4,131,68,TYPE,"_",0);
        else cap(k,4,131,68,MODE,"123",0);
        cap(k,4,206,72,TYPE,".",0);
        cap(k,4,282,70,TYPE,"/",0);
        cap(k,4,357,71,TYPE,"-",0);
    } else {
        ++k->focus; // Start on 2 abc.
        for (int i=0;i<12;++i) {
            int row=1+i/3,x=84+121*(i%3);
            if (i==9) cap(k,row,x,116,CHANGE_CASE,k->layer==LOWER?"*  ABC":"*  abc",0);
            else if (i==11) cap(k,row,x,116,MODE,k->layer==NUMBERS?"#  ?&":"#  123",0);
            else cap(k,row,x,116,GROUP,NULL,i==10?0:i+1);
        }
    }
    cap(k,5,86,86,SUFFIX,".com",0);
    cap(k,5,178,86,qwerty?SPACE:NEXT,qwerty?"Space":"Next",0);
    cap(k,5,257,60,SWITCH,"Keyboard",0);
    cap(k,5,330,74,SUBMIT,k->config.submit,0);
}

static void layout(dot_keyboard *k)
{
    const dk_config *cfg=&k->config;
    k->count=k->focus=0;
    ++k->revision;
    if (web(k)) {
        web_layout(k);
        k->column_x=k->caps[k->focus].x;
        return;
    }
    if (numeric(k)) {
        static const char *const keys[]={"1","2","3","4","5","6","7","8","9","-","0","."};
        for (int i=0;i<12;++i) {
            bool clear=i==9 && cfg->mode!=DK_SIGNED_DECIMAL;
            const char *s=clear?"Clear":i==11 && cfg->mode==DK_INTEGER?"00":keys[i];
            cap(k,i/3,(2*(i%3)+1)*205/3,129,clear?CLEAR:TYPE,s,0);
        }
        cap(k,4,131,139,DELETE_ONE,"Delete",0);
        cap(k,4,279,139,SUBMIT,cfg->submit,0);
        return;
    }
    bool message=cfg->mode==DK_MESSAGE;
    if (message && k->symbols) {
        static const char *const keys[]={
            "1","2","3","4","5","6","7","8","9","0",
            ".",",",":",";","/","?","&","=","+","-",
            "@","_","#","!","%","(",")","'","*","$"
        };
        for (int i=0;i<30;++i) cap(k,i/10,25+40*(i%10),36,TYPE,keys[i],0);
        for (int i=0;i<4;++i) cap(k,3,53+i*76,70,TYPE,cfg->shortcuts[i],0);
        cap(k,3,357,70,MODE,"ABC",0);
    } else if (k->symbols) {
        static const char *const keys[]={"1","2","3","4","5","6","7","8","9","0","Clear","ABC"};
        for (int i=0;i<16;++i)
            cap(k,i/4,58+98*(i%4),92,i==15?MODE:i==14?CLEAR:TYPE,
                i<4?cfg->shortcuts[i]:keys[i-4],0);
    } else if (cfg->qwerty) {
        letters(k,0);
        for (int i=0;i<4;++i) cap(k,3,53+i*76,70,TYPE,cfg->shortcuts[i],0);
        cap(k,3,357,70,MODE,"123",0);
    } else {
        static const char *const keys[]={"1","2 ABC","3 DEF","4 GHI","5 JKL","6 MNO","7 PQRS","8 TUV","9 WXYZ","Clear","0 Space","123"};
        for (int i=0;i<12;++i) {
            if (message && !i) cap(k,0,81,118,CHANGE_CASE,cfg->lowercase?"ABC":"abc",0);
            else cap(k,i/3,81+124*(i%3),118,i==0?TYPE:i==9?CLEAR:i==11?MODE:GROUP,keys[i],i==10?0:i+1);
        }
        k->focus=1;
    }
    bool space=k->symbols || cfg->qwerty;
    cap(k,4,70,62,DELETE_ONE,"Del",0);
    cap(k,4,143,74,space?SPACE:NEXT,space?"Space":"Next",0);
    cap(k,4,message?233:241,message?94:110,SWITCH,cfg->qwerty?"Keypad":"QWERTY",0);
    cap(k,4,message?328:336,message?86:70,SUBMIT,cfg->submit,0);
}

bool dk_open(dot_keyboard *k,const dk_config *cfg,char *buffer,size_t capacity)
{
    if (!k || !cfg || !buffer || capacity<2 || (unsigned)cfg->mode>DK_MESSAGE) return false;
    dk_config c=*cfg;
    if (!c.title) c.title="Enter text";
    if (!c.hint) c.hint="";
    if (!c.submit) c.submit=c.mode==DK_URL || c.mode==DK_SEARCH?"Go":"Done";
    static const char *const defaults[]={".",",","-","@"};
    for (int i=0;i<4;++i) {
        const char *s=c.shortcuts[i]?c.shortcuts[i]:defaults[i];
        if (!*s || strlen(s)>8) return false;
        for (const char *p=s;*p;++p) if (*p<' ' || *p>'~') return false;
        c.shortcuts[i]=s;
    }
    *k=(dot_keyboard){.config=c,.value=buffer,.capacity=capacity,.pending=-1};
    buffer[0]=0;
    layout(k);
    return true;
}

bool dk_is_qwerty(const dot_keyboard *k) { return k->config.qwerty; }

uint32_t dk_layout_revision(const dot_keyboard *k) { return k->revision; }
size_t dk_cursor(const dot_keyboard *k)
{
    size_t chars=0;
    for (size_t i=0;i<k->cursor;++i)
        if ((k->value[i]&0xc0)!=0x80) ++chars;
    return chars;
}

void dk_set_cursor(dot_keyboard *k,size_t position)
{
    if (!web(k) && k->config.mode!=DK_MESSAGE) return;
    k->skip=0;
    k->cursor=0;
    while (position && k->value[k->cursor]) {
        ++k->cursor;
        while ((k->value[k->cursor]&0xc0)==0x80) ++k->cursor;
        --position;
    }
    k->pending=-1;
    refresh(k);
}

dk_result dk_show_symbols(dot_keyboard *k)
{
    if (k->config.mode!=DK_MESSAGE || k->symbols) return DK_IDLE;
    k->pending=-1;
    k->symbols=true;
    layout(k);
    return DK_REDRAW;
}

bool dk_suffix_focused(const dot_keyboard *k)
{
    return k->caps[k->focus].action==SUFFIX;
}

dk_result dk_show_endings(dot_keyboard *k)
{
    if (!web(k) || k->endings) return DK_IDLE;
    k->pending=-1;
    k->endings=true;
    layout(k);
    return DK_REDRAW;
}

int dk_ending_index(const dot_keyboard *k)
{
    if (!k->endings) return -1;
    Cap key=k->caps[k->focus];
    return key.action==ENDING?key.digit:key.row==5?9:key.x>205?2:0;
}

dk_result dk_drag_endings(dot_keyboard *k,int start,int columns,int rows)
{
    if (!k->endings || (unsigned)start>=12) return DK_IDLE;
    int x=start%3,y=start/3;
    x=columns < -x?0:columns > 2-x?2:x+columns;
    y=rows < -y?0:rows > 3-y?3:y+rows;
    k->focus=2+y*3+x; // The two toolbar controls precede the grid.
    k->column_x=k->caps[k->focus].x;
    return DK_REDRAW;
}

bool dk_tick(dot_keyboard *k,uint32_t now)
{
    if (k->pending<0) return false;
    if (now-k->press_ms>=(web(k)?WEB_MS:KUI_MULTITAP_MS)) k->pending=-1;
    return true;
}

static void move(dot_keyboard *k,dk_button key)
{
    int dir=(key==DK_LEFT || key==DK_UP)?-1:1;
    Cap current=k->caps[k->focus];
    if (web(k)) k->pending=-1;
    if (key==DK_LEFT || key==DK_RIGHT) {
        do k->focus=(k->focus+k->count+dir)%k->count;
        while (k->caps[k->focus].row!=current.row);
    } else {
        int best=WIDTH,rows=web(k)?6:5;
        int target=(current.row+rows+dir)%rows;
        if (k->caps[k->count-1].action==COMPLETE) {
            int first=web(k)?1:0, above=web(k)?0:4;
            if (current.row==rows) target=dir>0?first:above;
            else if ((dir>0 && current.row==above) || (dir<0 && current.row==first)) target=rows;
        }
        int x=web(k)?k->column_x:current.x;
        for (int i=0;i<k->count;++i) {
            int d=abs(k->caps[i].x-x);
            if (k->caps[i].row==target &&
                (d<best || (d==best && numeric(k)))) {
                k->focus=i;
                best=d;
            }
        }
        // Keep the intended column through the staggered QWERTY rows.
        if (web(k) && current.action==LETTER && k->caps[k->focus].action==LETTER) return;
    }
    k->column_x=k->caps[k->focus].x;
}

static const char *group(const dot_keyboard *k,int digit)
{
    kui_multitap_mode_t mode=k->config.lowercase?KUI_MULTITAP_MODE_LOWER:KUI_MULTITAP_MODE_UPPER;
    if (web(k)) {
        static const char *const symbols[]={"~^","./:","-_","+%","?&","=#","@!","$*","()","',;"};
        if (k->layer==SYMBOLS) return symbols[digit];
        if (k->layer==NUMBERS || !digit) mode=KUI_MULTITAP_MODE_DIGITS;
        else if (digit==1) return "./-1";
        else mode=k->layer==LOWER?KUI_MULTITAP_MODE_LOWER:KUI_MULTITAP_MODE_UPPER;
    }
    return kui_multitap_chars((kui_multitap_key_t)digit,mode);
}

// Keep the caller's full-length field and insert complete shortcuts atomically.
static bool insert(dot_keyboard *k,const char *s,size_t len)
{
    size_t n=strlen(k->value);
    if (len>=k->capacity-n) return false;
    char *p=k->value+k->cursor;
    memmove(p+len,p,n-k->cursor+1);
    memcpy(p,s,len);
    k->cursor+=len;
    return true;
}

static dk_result activate(dot_keyboard *k,Cap key,uint32_t now)
{
    dk_tick(k,now);
    bool repeat=k->pending==k->focus && key.action==GROUP;
    k->pending=-1;
    if (key.action!=NEXT) k->skip=0;
    switch (key.action) {
    case GROUP: {
        if (key.digit>=2 && k->config.one_tap && predictive(k) && k->layer<NUMBERS) {
            char digit=(char)('0'+key.digit);
            insert(k,&digit,1);
            break;
        }
        const char *seq=group(k,key.digit);
        if (repeat) {
            k->cycle=seq[k->cycle+1]?k->cycle+1:0;
            k->value[k->cursor-1]=seq[k->cycle];
        } else {
            if (!insert(k,seq,1)) break;
            k->cycle=0;
        }
        if (seq[1]) {
            k->pending=k->focus;
            k->press_ms=now;
        }
        break;
    }
    case LETTER: {
        char ch=*key.label;
        if (k->config.mode==DK_TEXT && k->config.lowercase) ch+='a'-'A';
        insert(k,&ch,1);
        break;
    }
    case TYPE: case SPACE: case SUFFIX: case ENDING: {
        const char *s=key.action==SPACE?" ":key.label;
        if (numeric(k) && ((*s=='-' && k->cursor) || (*s=='.' && strchr(k->value,'.')))) break;
        insert(k,s,strlen(s));
        if (key.action==ENDING) { k->endings=false; layout(k); }
        break;
    }
    case COMPLETE: {
        size_t n=strlen(key.label),tail=strlen(k->value+k->cursor);
        if (n<k->capacity-k->word_start-tail) {
            char *dst=k->value+k->word_start;
            memmove(dst+n,k->value+k->cursor,tail+1);
            memcpy(dst,key.label,n);
            k->cursor=k->word_start+n;
        }
        break;
    }
    case DELETE_ONE:
        if (k->cursor) {
            char *p=k->value+k->cursor;
            do --k->cursor; while (k->cursor && (k->value[k->cursor]&0xc0)==0x80);
            memmove(k->value+k->cursor,p,strlen(p)+1);
        }
        break;
    case CLEAR: k->value[0]=0; k->cursor=0; break;
    case NEXT:
        if (k->config.one_tap && k->cursor && k->value[k->cursor-1]>='2' &&
            k->value[k->cursor-1]<='9' && k->caps[k->count-1].action==COMPLETE)
            ++k->skip;
        break;
    case SWITCH:
        k->config.qwerty=!k->config.qwerty;
        k->symbols=false;
        k->layer=LOWER;
        layout(k);
        break;
    case CHANGE_CASE:
        if (k->config.mode==DK_MESSAGE) k->config.lowercase=!k->config.lowercase;
        else k->layer=k->layer==LOWER?UPPER:LOWER;
        layout(k);
        break;
    case MODE:
        if (web(k)) k->layer=k->layer==NUMBERS?SYMBOLS:NUMBERS;
        else k->symbols=!k->symbols;
        layout(k);
        break;
    case EXIT:
        if (!k->endings) return DK_CANCEL;
        k->endings=false;
        layout(k);
        break;
    case SUBMIT: return web(k) && !*k->value?DK_REDRAW:DK_SUBMIT;
    }
    refresh(k);
    return DK_REDRAW;
}

dk_result dk_press(dot_keyboard *k,dk_button key,uint32_t now)
{
    if ((unsigned)key>DK_BACK) return DK_IDLE;
    if (key==DK_BACK) {
        if (k->endings) return activate(k,(Cap){.action=EXIT},now);
        if (!k->value[0]) return DK_CANCEL;
        return activate(k,(Cap){.action=DELETE_ONE},now);
    }
    if (key==DK_ACCEPT) return activate(k,k->caps[k->focus],now);
    move(k,key);
    return DK_REDRAW;
}

dk_result dk_tap(dot_keyboard *k,int x,int y,uint32_t now)
{
    if ((unsigned)x>=WIDTH || (unsigned)y>=HEIGHT) return DK_IDLE;
    if (!web(k) && y<NUM_TOP) return x<106?DK_CANCEL:DK_IDLE;
    if (numeric(k)) {
        int i=y>=FOOT?12+(x>=205):(y-NUM_TOP)/NUM_STEP*3+x*3/WIDTH;
        return activate(k,k->caps[i],now);
    }
    for (int i=0;i<k->count;++i) {
        Cap key=k->caps[i];
        if (web(k) || predictive(k)) {
            int h=key_height(k);
            if ((web(k) && key.action==LETTER) || (unsigned)(x-key.x+key.width/2)>=(unsigned)key.width ||
                (unsigned)(y-key.y+h/2)>=(unsigned)h) continue;
        } else if (abs(key.x-x)>key.width/2+2 || abs(key.y-y)>STEP/2) continue;
        k->focus=i;
        k->column_x=key.x;
        return activate(k,key,now);
    }
    return DK_IDLE;
}

static dk_role role_for(const dot_keyboard *k,Cap key)
{
    if (numeric(k)) return DK_NUMBER_KEY;
    if (key.action==SUBMIT) return DK_PRIMARY;
    if (key.action==COMPLETE) return DK_SUGGESTION;
    if (!web(k)) return DK_KEY;
    switch (key.action) {
    case LETTER: return DK_COMPACT;
    case CHANGE_CASE: case MODE: return DK_MODIFIER;
    case SUFFIX: return DK_SUFFIX;
    case SWITCH: return DK_SWITCH;
    case DELETE_ONE: return DK_ERASE;
    case EXIT: if (!key.row) return DK_EXIT; break;
    }
    return DK_KEY;
}

static void draw_field(dot_keyboard *k,const char *error,dk_paint paint,void *ctx)
{
    bool number=numeric(k);
    paint(ctx,&(dk_item){DK_TITLE,205,number?25:23,204,0,20,k->config.title,false,false});
    paint(ctx,&(dk_item){DK_CAPTION,55,number?60:61,90,0,20,"Back",false,false});
    size_t n=strlen(k->value);
    if (error) paint(ctx,&(dk_item){DK_ERROR,222,66,270,0,20,error,false,false});
    else if (!n) paint(ctx,&(dk_item){DK_CAPTION,number?237:241,number?65:62,278,0,20,k->config.hint,false,false});
    else {
        char buf[16];
        size_t visible=number?9:11, start=n>visible?n-visible:0;
        while ((k->value[start]&0xc0)==0x80) ++start;
        snprintf(buf,sizeof buf,"%s%s_",start?"...":"",k->value+start);
        paint(ctx,&(dk_item){DK_VALUE,number?239:241,number?65:62,280,0,number?28:24,buf,false,false});
    }
}

void dk_draw(dot_keyboard *k,uint32_t now,const char *error,dk_paint paint,void *ctx)
{
    dk_tick(k,now);
    if (!web(k)) draw_field(k,error,paint,ctx);
    else if (k->endings) paint(ctx,&(dk_item){DK_TITLE,205,55,196,0,20,"Domain ending",false,false});
    if (k->pending>=0) {
        uint32_t elapsed=now-k->press_ms;
        if (web(k)) {
            int width=1+353*(WEB_MS-elapsed)/WEB_MS;
            paint(ctx,&(dk_item){DK_TIMER,28+width/2,147,width,3,0,"",false,false});
        } else {
            int width=280*(KUI_MULTITAP_MS-elapsed)/KUI_MULTITAP_MS;
            paint(ctx,&(dk_item){DK_TIMER,98+width/2,88,width,4,0,"",false,false});
        }
    }
    for (int i=0;i<k->count;++i) {
        Cap key=k->caps[i];
        const char *label=key.label;
        char buf[12];
        if (key.action==LETTER) {
            buf[0]=*label;
            buf[1]=0;
            label=buf;
        } else if (k->config.mode==DK_MESSAGE && k->config.lowercase && key.action==GROUP && key.digit) {
            const char *letters=group(k,key.digit);
            snprintf(buf,sizeof buf,"%d %.*s",key.digit,(int)strlen(letters)-1,letters);
            label=buf;
        } else if (web(k) && key.action==GROUP) {
            label=group(k,key.digit);
            if (k->layer<NUMBERS && key.digit) {
                snprintf(buf,sizeof buf,"%d  %.*s",key.digit,(int)strlen(label)-1,label);
                label=buf;
            }
        }
        dk_role role=role_for(k,key);
        int h=numeric(k)?(key.row==4?64:71):key_height(k);
        int font=role==DK_SUGGESTION?16:web(k) && role!=DK_COMPACT && role!=DK_PRIMARY?20:24;
        paint(ctx,&(dk_item){role,key.x,key.y,key.width,h,font,label,i==k->focus,i==k->pending});
    }
}
