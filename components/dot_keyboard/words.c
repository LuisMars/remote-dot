// SPDX-License-Identifier: GPL-3.0-only
#include "words.h"
#include <string.h>

// The editor only emits ASCII and the precomposed Spanish letters below.
// A recognized letter occupies one byte, or two with a leading C3.
static int letter(const char *p, const char *end)
{
    if (p==end) return -1;
    unsigned char c=*p;
    if (c>='A' && c<='Z') return c-'A';
    if (c>='a' && c<='z') return c-'a';
    if (c!=0xc3 || p+1==end) return -1;
    switch ((unsigned char)p[1] | 32) {
    case 0xa1: return 0;  // á
    case 0xa9: return 4;  // é
    case 0xad: return 8;  // í
    case 0xb1: return 13; // ñ
    case 0xb3: return 14; // ó
    case 0xba: case 0xbc: return 20; // ú ü
    default: return -1;
    }
}

static size_t width(const char *p) { return (unsigned char)*p==0xc3 ? 2 : 1; }

static const char digits[]="22233344455566677778889999";

static int bucket(const char *p,const char *end,bool keypad)
{
    if (keypad) return (p[0]-'2')*8+p[1]-'2';
    int a=letter(p,end);
    if (a<0) return -1;
    int b=letter(p+width(p),end);
    return b<0?-1:(digits[a]-'2')*8+digits[b]-'2';
}

bool dk_dictionary_open(dk_dictionary *out,const void *data,size_t length)
{
    if (!out || !data || !length) return false;
    dk_dictionary d={.data=data};
    const char *p=d.data,*end=p+length;
    d.ranked=length>=4 && !memcmp(data,"DK2\n",4);
    if (d.ranked) p+=4;
    if (p==end) return false;
    int next=0;
    while (p<end) {
        int initial=d.ranked?bucket(p,end,false):letter(p,end);
        if (initial<0 || initial<next-1) return false;
        while (next<=initial) d.offsets[next++]=(size_t)(p-d.data);
        const char *word=p;
        while (p<end && *p!='\n') {
            if (letter(p,end)<0) return false;
            p+=width(p);
        }
        if (p==end || p-word>=DK_WORD_BYTES) return false;
        ++p;
    }
    while (next<=(d.ranked?64:26)) d.offsets[next++]=length;
    *out=d;
    return true;
}

// 0 for no match, 1 for an exact match, 2 for a longer completion.
static int match(const char *word,const char *end,const char *prefix,const char *cursor,bool keypad)
{
    while (prefix<cursor) {
        int ch=letter(word,end);
        if (ch<0 || (keypad?digits[ch]!=*prefix:ch!=letter(prefix,cursor))) return 0;
        word+=width(word);
        prefix+=width(prefix);
    }
    return word==end?1:2;
}

static void capitalize(char *s,bool all)
{
    for (;;) {
        unsigned char c=*s;
        if (c==0xc3) {
            ++s;
            *s=(char)((unsigned char)*s & ~32u);
        } else if (c>='a' && c<='z') *s-='a'-'A';
        if (!all || !*++s) return;
    }
}

static int collect(const dot_keyboard *k,const char *prefix,const char *cursor,
                   bool keypad,bool title,bool upper,char out[][DK_WORD_BYTES])
{
    int first=letter(prefix,cursor),last=first+1;
    if (keypad) {
        first=(int)(strchr(digits,*prefix)-digits);
        last=(int)(strrchr(digits,*prefix)-digits)+1;
    }
    int group=bucket(prefix,cursor,keypad);
    int count=0;
    size_t skip=k->skip;
    size_t available=k->capacity-strlen(k->value)+(size_t)(cursor-prefix);
    // Exact keypad words precede longer matches, even from a later list.
    for (int pass=keypad?1:2;pass<=2;++pass) {
        for (int i=0;i<DK_LISTS;++i) {
            const dk_dictionary *d=k->config.lists[i];
            if (!d || !d->data) continue;
            const char *end=d->data+d->offsets[d->ranked?group+1:last];
            for (const char *w=d->data+d->offsets[d->ranked?group:first];w<end;) {
                const char *line=memchr(w,'\n',(size_t)(end-w));
                size_t n=(size_t)(line-w);
                int kind=match(w,line,prefix,cursor,keypad);
                if (n<available && kind && (!keypad || kind==pass)) {
                    char *s=out[count];
                    memcpy(s,w,n);
                    s[n]=0;
                    if (title) capitalize(s,upper);
                    bool duplicate=n==(size_t)(cursor-prefix) && !memcmp(s,prefix,n);
                    for (int j=0;j<count;++j) if (!strcmp(out[j],s)) duplicate=true;
                    if (!duplicate && ++count==DK_SUGGESTIONS) {
                        if (!skip) return count;
                        --skip;
                        count=0;
                    }
                }
                w=line+1;
            }
        }
    }
    return count;
}

int dk_complete(const dot_keyboard *k,size_t *start,char out[][DK_WORD_BYTES])
{
    const char *base=k->value,*cursor=base+k->cursor,*p=cursor;
    if (letter(cursor,cursor+strlen(cursor))>=0) return 0;
    bool keypad=k->config.one_tap && !k->config.qwerty && cursor>base &&
                cursor[-1]>='2' && cursor[-1]<='9';
    if (keypad) {
        if (*cursor>='0' && *cursor<='9') return 0;
        while (p>base && p[-1]>='2' && p[-1]<='9') --p;
        if (cursor-p<2 || cursor-p>=DK_WORD_BYTES) return 0;
        *start=(size_t)(p-base);
        bool upper=k->config.mode==DK_SEARCH?k->layer==UPPER:!k->config.lowercase;
        return collect(k,p,cursor,true,upper,upper,out);
    }
    int letters=0;
    bool upper=true;
    while (p>base) {
        const char *prev=p-1;
        if ((unsigned char)*prev>=128 && prev>base) --prev;
        if (letter(prev,p)<0) break;
        unsigned char last=p[-1];
        if ((last>='a' && last<='z') || last>=0xa0) upper=false;
        ++letters;
        p=prev;
    }
    if (letters<2 || cursor-p>=DK_WORD_BYTES) return 0;
    *start=(size_t)(p-base);
    bool title=(*p>='A' && *p<='Z') || (width(p)==2 && (unsigned char)p[1]<0xa0);
    return collect(k,p,cursor,false,title,upper,out);
}
