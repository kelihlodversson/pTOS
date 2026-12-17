/* MagiC file selection using the GEM selector resource and CDIS surfaces.
 * GPL-2.0-or-later. */
#include "fsel_context.h"
#include "fslx.h"
#include "application.h"
#include "app_context.h"
#include "resource_context.h"
#include "../pt-libc/include/mint/dreadents.h"
#include "vfs_encoding.h"
#include "runtime_state.h"
#include "vfs_path.h"
#include "hosted_runtime.h"
#include "../../fs/xfs_time.h"
#include "string.h"

#define ROWS (F9NAME-F1NAME+1)
#define SETTINGS AES_RAM_DIR "\\AESFSLX.DAT"
#define KIND (NAME|CLOSER|MOVER)

typedef struct entry {
    struct entry *next;
    UQUAD size;
    ULONG date, order;
    BOOL directory, selected;
    char alias[LEN_ZFNAME], name[];
} ENTRY;

struct _fslx_dialog {
    XFSL_DIALOG *next;
    FSEL_CONTEXT ui;
    ULONG token, routine;
    XFSL_FILTER filter;
    WORD pathlen, namelen, handle, flags, sort, display;
    BOOL classic, modal, opened, busy, done, accepted, error;
    const char *patterns, *mask, *paths, *history;
    char *lists;
    BOOL interrupted, editing, unavailable;
    const char *source;
    ENTRY *items, *cursor;
    LONG count, first, focus;
    char input[VFS_PATH_MAX+MAXPATHLEN], custom[MAXPATHLEN+1];
    char shortpath[MAXPATHLEN], path[VFS_PATH_MAX], name[VFS_NAME_MAX], title[128];
    char rows[ROWS][64], dir[64], edit[64], heading[64], order[12], label[64];
};

static LONG length(const char *s, LONG max, BOOL list)
{
    LONG i;
    if (s) for (i = 0; i < max; i++)
        if (!s[i] && (!list || (i && !s[i-1]))) return i+1;
    return -1;
}

static int fold(unsigned char c)
{
    return c >= 'a' && c <= 'z' ? c-'a'+'A' : c;
}

static int compare(const char *a, const char *b)
{
    while (*a && fold(*a) == fold(*b)) { a++; b++; }
    return fold(*a)-fold(*b);
}

static const char *next_character(const char *s, BOOL utf8)
{
    s++;
    if (utf8) while (((UBYTE)*s & 0xc0) == 0x80) s++;
    return s;
}

/* Backtrack only to the last star, including for comma-separated masks. */
static BOOL matches(const char *mask, const char *name, BOOL utf8)
{
    const char *end, *star, *retry, *p, *s;
    do {
        end = mask;
        while (*end && *end != ',') end++;
        if (end-mask == 3 && !strncmp(mask,"*.*",3)) return TRUE;
        p = mask; s = name; star = retry = NULL;
        while (*s) {
            if (p < end && *p == '*') { star = ++p; retry = s; }
            else if (p < end && *p == '?') { p++; s = next_character(s,utf8); }
            else if (p < end && fold(*p) == fold(*s)) { p++; s++; }
            else if (star) { p = star; s = retry = next_character(retry,utf8); }
            else break;
        }
        while (p < end && *p == '*') p++;
        if (!*s && p == end) return TRUE;
        mask = end+1;
    } while (*end);
    return FALSE;
}

static const char *extension(const char *name)
{
    const char *dot = strrchr(name,'.');
    return dot ? dot+1 : "";
}

static BOOL before(ENTRY *a, ENTRY *b, WORD sort)
{
    int diff;
    if (sort == SORTBYNONE) return a->order < b->order;
    if (a->directory != b->directory) return a->directory;
    if (sort == SORTBYDATE && a->date != b->date) return a->date > b->date;
    if (sort == SORTBYSIZE && a->size != b->size) return a->size > b->size;
    if (sort == SORTBYTYPE) {
        diff = compare(extension(a->name),extension(b->name));
        if (diff) return diff < 0;
    }
    return compare(a->name,b->name) <= 0;
}

static ENTRY *sorted(ENTRY *a, LONG n, WORD sort)
{
    ENTRY *b = a, *head, **tail = &head;
    LONG i;
    if (n < 2) return a;
    for (i = 1; i < n/2; i++) b = b->next;
    head = b->next; b->next = NULL;
    a = sorted(a,n/2,sort);
    b = sorted(head,n-n/2,sort);
    while (a && b) {
        ENTRY **pick = before(a,b,sort) ? &a : &b;
        *tail = *pick; *pick = (*pick)->next; tail = &(*tail)->next;
    }
    *tail = a ? a : b;
    return head;
}

static void release(ENTRY *item)
{
    while (item) {
        ENTRY *next = item->next;
        aes_resource_discard(item);
        item = next;
    }
}

static BOOL follow(const char *path, const char *name, XFSL_XATTR *a, UQUAD *size)
{
    char full[VFS_PATH_MAX];
    GEMDOS_STAT64 st;
    if (strlen(path)+strlen(name) >= sizeof(full)) return FALSE;
    strcpy(full,path); strcat(full,name);
    if ((LONG)aes_gemdos_call(GEMDOS_FSTAT64,0,(uintptr_t)full,(uintptr_t)&st) < 0) return FALSE;
    *size = st.size;
    a->mode = st.mode; a->index = st.inode; a->dev = st.device;
    a->rdev = st.special_device; a->nlink = st.links; a->uid = st.uid; a->gid = st.gid;
    a->size = st.size; a->blksize = st.block_size;
    a->nblocks = st.block_size < 512 ? st.blocks : st.blocks/(st.block_size>>9);
    xfs_dos_time(st.modification.seconds,0,&a->mdate,&a->mtime);
    xfs_dos_time(st.access.seconds,0,&a->adate,&a->atime);
    xfs_dos_time(st.change.seconds,0,&a->cdate,&a->ctime);
    a->attr = (st.mode & 0170000) == 0040000 ? FA_SUBDIR : 0;
    return TRUE;
}

/* A single XFS record supplies both spellings of the same entry. Never
 * correlate two directory walks by position or synthesize a DOS alias. */
static LONG read_entry(LONG fd, char *name, char *alias, XFSL_XATTR *a, BOOL dos, UQUAD *size)
{
    UBYTE data[PTOS_DENT_MAX];
    struct ptos_dirent h;
    struct ptos_dirstat st;
    const char *text = (char *)data+sizeof(h);
    LONG bytes;
    for (;;) {
        bytes = aes_gemdos_call4(GEMDOS_DREADENTS,fd,(uintptr_t)data,sizeof(data),
                                 DENT_SINGLE|DENT_STAT|(dos ? 0 : DENT_SHORTNAME));
        if (bytes <= 0) return bytes ? bytes : ENMFIL;
        if ((ULONG)bytes < sizeof(h)+sizeof(st)) return ERANGE;
        memcpy(&h,data,sizeof(h));
        if (h.reclen != (ULONG)bytes || h.stat_offset != h.reclen-sizeof(st) ||
            sizeof(h)+h.namelen+1+(h.shortlen ? h.shortlen+1 : 0) > h.stat_offset ||
            h.namelen >= VFS_NAME_MAX || text[h.namelen] ||
            (h.shortlen && text[h.namelen+1+h.shortlen])) return ERANGE;
        memcpy(&st,data+h.stat_offset,sizeof(st));
        if (!st.status) break;
    }
    alias[0] = 0;
    if (dos || h.shortlen) {
        const char *short_name = dos ? text : text+h.namelen+1;
        if (!vfs_valid_utf8((const UBYTE *)short_name,strlen(short_name)) ||
            vfs_utf8_to_atari(short_name,alias,LEN_ZFNAME) < 0)
            return ERANGE;
    }
    strcpy(name,dos ? alias : text);
    if (size) *size = st.size;
    *a = (XFSL_XATTR){st.mode,st.index,st.dev,st.rdev,st.nlink,st.uid,st.gid,
        st.size,st.blksize,st.blksize < 512 ? st.blocks : st.blocks/(st.blksize>>9),
        st.mtime,st.mtime>>16,st.atime,st.atime>>16,st.ctime,st.ctime>>16,st.attr,0,{0,0}};
    return 0;
}

static LONG open_dir(const char *path, BOOL dos)
{
    return (LONG)aes_gemdos_call(0x3d,(uintptr_t)path,
        FO_DIRECTORY|FO_NOINHERIT|FO_CLOFORK|(dos ? FO_SHORTNAME : 0),0);
}

/* Commit a new listing only after the directory has been closed successfully. */
static BOOL browse(XFSL_DIALOG *d, char *path, FSLX_CALLBACK *bridge)
{
    LONG count = 0, rc, fd;
    ENTRY *items = NULL, *e;
    char name[VFS_NAME_MAX], alias[LEN_ZFNAME];
    XFSL_XATTR attr;
    UQUAD size;
    char pattern[3*MAXPATHLEN];
    WORD keep;
    if (d->classic && vfs_atari_to_utf8(d->mask,pattern,sizeof(pattern)) < 0) return FALSE;
    fd = open_dir(path,d->flags & DOSMODE);
    if (fd == ENSMEM) return FALSE;
    if (fd < 0) goto directory_error;
    while (!(rc = read_entry(fd,name,alias,&attr,d->flags & DOSMODE,&size))) {
        if (!strcmp(name,".") || !strcmp(name,"..")) continue;
        /* MiNT FAT and POSIX providers use different link type bits. */
        if (!(d->flags & NFOLLOWSLKS) &&
            ((attr.mode & 0170000) == 0160000 || (attr.mode & 0170000) == 0120000) &&
            !follow(path,name,&attr,&size)) continue;
        keep = 1;
        if (d->routine) {
            keep = bridge && bridge->invoke ?
                bridge->invoke(bridge->context,d->routine,path,name,&attr) : -1;
            if (keep < 0) { d->interrupted = TRUE; break; }
        } else if (d->filter) keep = d->filter(path,name,&attr);
        if (!keep || (!(attr.attr & FA_SUBDIR) &&
            !matches(d->classic ? pattern : d->mask,name,!(d->flags & DOSMODE)) &&
            !(d->classic && *alias && matches(d->mask,alias,FALSE)))) continue;
        e = aes_temporary_alloc(sizeof(*e)+strlen(name)+1,d->ui.global);
        if (!e) break;
        e->directory = !!(attr.attr & FA_SUBDIR);
        e->size = size; e->date = ((ULONG)attr.mdate<<16)|attr.mtime;
        e->selected = FALSE; e->order = count++;
        strcpy(e->alias,alias); strcpy(e->name,name); e->next = items; items = e;
    }
    if ((LONG)aes_gemdos_call(0x3e,fd,0,0) < 0 || rc != ENMFIL) {
        release(items);
        if (!rc || rc == ENSMEM) return FALSE; /* Allocation failure or interrupted filter. */
        goto directory_error;
    }
    d->unavailable = FALSE;
    release(d->items);
    d->items = sorted(items,count,d->sort);
    d->count = count; d->first = 0; d->focus = -1;
    if (path != d->path) strcpy(d->path,path);
    return TRUE;
directory_error:
    /* Classic callers can still cancel or change drives after a failed
     * initial directory read. Never allow OK on an unverified directory. */
    if (!d->classic || *d->path) return FALSE;
    strcpy(d->path,path);
    d->unavailable = TRUE;
    return TRUE;
}

static ENTRY *at(XFSL_DIALOG *d, LONG index)
{
    ENTRY *e = d->items;
    if (index < 0) return NULL;
    while (e && index--) e = e->next;
    return e;
}

static void clear_selection(XFSL_DIALOG *d)
{
    ENTRY *e;
    for (e = d->items; e; e = e->next) e->selected = FALSE;
}

static void select_entry(XFSL_DIALOG *d, LONG index, BOOL add)
{
    ENTRY *e = at(d,index);
    if (!e) return;
    if (!add || !(d->flags & GETMULTI)) clear_selection(d);
    d->focus = index;
    if (index < d->first) d->first = index;
    if (index >= d->first+ROWS) d->first = index-ROWS+1;
    if (e->directory || (d->classic && !*e->alias)) return;
    e->selected = !e->selected;
    strcpy(d->name,e->selected ? e->name : "");
}

/* Translate an initial classic path component by component. Keep both
 * spellings during navigation without changing the caller's current drive. */
static BOOL alias_path(XFSL_DIALOG *d, const char *input, FSLX_CALLBACK *bridge)
{
    char full[VFS_PATH_MAX], dos[VFS_PATH_MAX], name[VFS_NAME_MAX], alias[LEN_ZFNAME];
    const char *p = input+3;
    BOOL initial = d->classic && !*d->path;
    XFSL_XATTR attr;
    LONG fd, rc;
    memcpy(full,input,3); full[3] = 0; strcpy(dos,full);
    while (*p) {
        const char *end = vfs_component_end(p);
        LONG len = end-p;
        if (!*end || !len) return FALSE;
        fd = open_dir(full,FALSE);
        if (fd == ENSMEM) return FALSE;
        if (fd < 0) goto missing;
        while (!(rc = read_entry(fd,name,alias,&attr,FALSE,NULL))) {
            LONG i;
            if (!*alias) continue;
            for (i = 0; i < len && alias[i] && fold(alias[i]) == fold(p[i]); i++) {}
            if ((i == len && !alias[i]) ||
                (strlen(name) == (ULONG)len && !strncmp(p,name,len))) break;
        }
        if ((LONG)aes_gemdos_call(0x3e,fd,0,0) < 0 || rc == ENSMEM) return FALSE;
        if (rc) goto missing;
        if (strlen(full)+strlen(name)+1 >= sizeof(full) ||
            strlen(dos)+strlen(alias)+1 >= sizeof(dos)) return FALSE;
        strcat(full,name); strcat(full,"\\");
        strcat(dos,alias); strcat(dos,"\\");
        p = end+1;
    }
    if (!d->classic) return browse(d,dos,bridge);
    if (strlen(dos) >= LEN_ZPATH || strlen(dos)+strlen(d->mask) >= sizeof(d->shortpath) ||
        !browse(d,full,bridge)) return FALSE;
    if (d->unavailable && dos[3]) goto missing;
    strcpy(d->shortpath,dos);
    return TRUE;
missing:
    /* Only the initial classic lookup can recover by browsing the root.
     * Navigation failures leave the existing listing untouched. */
    if (!initial || 3+strlen(d->mask) >= sizeof(d->shortpath)) return FALSE;
    full[3] = 0;
    d->path[0] = 0;
    if (!browse(d,full,bridge)) return FALSE;
    strcpy(d->shortpath,full);
    return TRUE;
}

static BOOL change_path(char *path, ULONG size, const char *part)
{
    char *end;
    if (part) {
        if (!*part || strlen(path)+strlen(part)+1 >= size) return FALSE;
        strcat(path,part); strcat(path,"\\");
    } else {
        if (strlen(path) <= 3) return FALSE;
        path[strlen(path)-1] = 0;
        end = strrchr(path,'\\');
        if (!end) return FALSE;
        end[1] = 0;
    }
    return TRUE;
}

static void navigate(XFSL_DIALOG *d, ENTRY *child, const char *absolute, FSLX_CALLBACK *bridge)
{
    char path[VFS_PATH_MAX], dos[MAXPATHLEN];
    if (absolute) {
        if (strlen(absolute) < 3 || strlen(absolute) >= sizeof(path) ||
            absolute[1] != ':' || absolute[2] != '\\' ||
            absolute[strlen(absolute)-1] != '\\') goto fail;
        strcpy(path,absolute);
        if (d->classic || (d->flags & DOSMODE)) {
            if (!alias_path(d,path,bridge)) goto fail;
            d->name[0] = 0;
            return;
        }
    } else {
        strcpy(path,d->path);
        if (!change_path(path,sizeof(path),child ? child->name : NULL)) goto fail;
        if (d->classic) {
            strcpy(dos,d->shortpath);
            if (!change_path(dos,sizeof(dos),child ? child->alias : NULL) ||
                strlen(dos) >= LEN_ZPATH || strlen(dos)+strlen(d->mask) >= sizeof(dos)) goto fail;
        }
    }
    if (!browse(d,path,bridge)) goto fail;
    if (d->classic) strcpy(d->shortpath,dos);
    d->name[0] = 0;
    return;
fail:
    d->error = TRUE;
}

static void edit_path(XFSL_DIALOG *d)
{
    strcpy(d->input,d->path);
    if (d->classic) {
        ULONG n = strlen(d->input);
        if (vfs_atari_to_utf8(d->mask,d->input+n,sizeof(d->input)-n) < 0) {
            d->error = TRUE;
            return;
        }
    }
    d->editing = TRUE;
}

static void apply_path(XFSL_DIALOG *d, FSLX_CALLBACK *bridge)
{
    const char *old = d->mask;
    char *mask = strrchr(d->input,'\\');
    char saved[MAXPATHLEN], first = 0;
    if (!mask || (!d->classic && mask[1])) { d->error = TRUE; return; }
    if (d->classic) {
        mask++;
        if (mask-d->input >= VFS_PATH_MAX || !vfs_valid_utf8((const UBYTE *)mask,strlen(mask)) ||
            vfs_utf8_to_atari(*mask ? mask : "*.*",saved,sizeof(saved)) < 0) {
            d->error = TRUE;
            return;
        }
        first = *mask;
        *mask = 0;
        d->mask = saved;
    }
    navigate(d,NULL,d->input,bridge);
    d->mask = old;
    if (d->classic) {
        if (d->error) *mask = first;
        else {
            strcpy(d->custom,saved);
            d->custom[strlen(saved)+1] = 0;
            d->mask = d->patterns = d->custom;
            d->source = NULL;
        }
    }
    d->editing = d->error;
}

/* Only presentation strings are shortened. The selected entry and caller
 * buffers always use complete names. */
static void display_text(char *out, const char *s, int width, BOOL tail)
{
    int n = strlen(s);
    char converted[VFS_PATH_MAX+MAXPATHLEN];
    if (n < (int)sizeof(converted) && vfs_valid_utf8((const UBYTE *)s,n) &&
        vfs_utf8_to_atari(s,converted,sizeof(converted)) >= 0) {
        s = converted;
        n = strlen(s);
    }
    if (width > 62) width = 62;
    if (width < 2) { *out = 0; return; }
    if (n <= width) { strcpy(out,s); return; }
    if (tail) { *out++ = '<'; strcpy(out,s+n-width+1); }
    else { memcpy(out,s,width-1); out[width-1] = '>'; out[width] = 0; }
}

static void field(OBJECT *o, char *s, BOOL box)
{
    TEDINFO *t = o->ob_spec.tedinfo;
    o->ob_type = box ? G_BOXTEXT : G_TEXT;
    o->ob_flags &= ~EDITABLE;
    t->te_ptext = s; t->te_txtlen = strlen(s)+1;
    t->te_just = TE_LEFT;
}

static BOOL paint(XFSL_DIALOG *d)
{
    static const char *const modes[] = {"By name","By date","By size","By type","Unsorted"};
    FSEL_CONTEXT *c = &d->ui;
    OBJECT *t = c->objects;
    AESGLOBAL *g = c->global;
    AES_WINDOW_SCOPE scope = {0};
    GRECT clip = c->bounds;
    ENTRY *e = at(d,d->first);
    WORD i, cell = c->metrics.wchar, height = t[FSVSLID].ob_height;
    BOOL ok;
    if (!d->modal) {
        if (!mt_wind_get_grect(d->handle,WF_WORKXYWH,&clip,g) ||
            !mt_wind_draw_begin(d->handle,&scope,g)) return FALSE;
        t->ob_x = clip.g_x; t->ob_y = clip.g_y;
    }
    display_text(d->label,d->unavailable ? "Cannot read directory" : d->error ? "Check path or name" :
                 d->modal ? d->title : "Select file",t->ob_width/cell-2,FALSE);
    t[FSTITLE].ob_spec.free_string = d->label;
    t[FSTITLE].ob_width = strlen(d->label)*cell;
    t[FSTITLE].ob_x = (t->ob_width-t[FSTITLE].ob_width)/2;
    display_text(d->dir,d->editing ? d->input : d->path,t[FSDIRECT].ob_width/cell-1,TRUE);
    display_text(d->edit,d->name,t[FSSELECT].ob_width/cell-1,TRUE);
    t[FSDIRECT].ob_state = d->editing ? SELECTED : NORMAL;
    if (!d->editing && strlen(d->edit) < sizeof(d->edit)-1) strcat(d->edit,"_");
    field(t+FSDIRECT,d->dir,TRUE);
    field(t+FSSELECT,d->edit,TRUE);
    strcpy(d->order,modes[d->sort]);
    field(t+FS_SORT,d->order,TRUE);
    c->sort_text.te_just = TE_CNTR;
    display_text(d->heading,!strcmp(d->mask,"*") || !strcmp(d->mask,"*.*") ?
                 "All files" : d->mask,t[FTITLE].ob_width/cell-1,FALSE);
    field(t+FTITLE,d->heading,TRUE);
    t[FTITLE].ob_spec.tedinfo->te_just = TE_CNTR;
    for (i = 0; i < ROWS; i++) {
        OBJECT *row = t+F1NAME+i;
        char *s = d->rows[i];
        *s = 0;
        row->ob_state = NORMAL;
        if (e) {
            *s++ = e->directory ? 7 : ' ';
            if (d->display) {
                const char *p = e->name;
                int j = 0;
                while (*p && *p != '.' && j < 8) s[j++] = *p++;
                while (j < 9) s[j++] = ' ';
                strcpy(s+j,extension(e->name));
            } else display_text(s,e->name,row->ob_width/cell-1,FALSE);
            if (e->selected || (e->directory && d->focus == d->first+i)) row->ob_state = SELECTED;
            if (d->classic && !e->alias[0]) row->ob_state |= DISABLED;
            e = e->next;
        }
        field(row,d->rows[i],FALSE);
    }
    for (i = 0; i < 26; i++)
        t[FS1STDRV+i].ob_state = !(c->drives & (1UL<<i)) ? DISABLED :
            (i == fold(d->path[0])-'A' ? SELECTED : NORMAL);
    t[FSVELEV].ob_height = d->count <= ROWS ? height : height*ROWS/d->count;
    if (t[FSVELEV].ob_height < cell) t[FSVELEV].ob_height = cell;
    t[FSVELEV].ob_y = d->count <= ROWS ? 0 :
        (height-t[FSVELEV].ob_height)*d->first/(d->count-ROWS);
    ok = mt_objc_draw(t,0,8,clip.g_x,clip.g_y,clip.g_w,clip.g_h,g);
    if (!d->modal && !mt_wind_draw_end(&scope,g)) ok = FALSE;
    return ok;
}

static BOOL valid_dos(const char *s)
{
    int n = 0, max = 8;
    for (; *s; s++) {
        if (*s == '.' && max == 8 && n) { max = 3; n = 0; continue; }
        if (*s == '.' || (UBYTE)*s <= ' ' || strrchr("\"*+,/:;<=>?[\\]|",*s) || ++n > max) return FALSE;
    }
    return max == 8 || n;
}

static const char *result_name(XFSL_DIALOG *d, ENTRY *e)
{
    return d->classic ? e->alias : e->name;
}

/* The shared editor uses UTF-8. Classic validation and write-back use the
 * same lossless Atari conversion, including on cancellation. */
static BOOL classic_name(XFSL_DIALOG *d, char *name)
{
    return vfs_valid_utf8((const UBYTE *)d->name,strlen(d->name)) &&
           vfs_utf8_to_atari(d->name,name,LEN_ZFNAME) >= 0 &&
           strlen(name) < (ULONG)d->namelen && valid_dos(name);
}

static void accept(XFSL_DIALOG *d)
{
    ENTRY *e;
    LONG count = 0;
    char name[LEN_ZFNAME];
    const char *path = d->classic ? d->shortpath : d->path;
    if (d->unavailable) return;
    if (strlen(path)+(d->classic ? strlen(d->mask) : 0) >= (ULONG)d->pathlen) goto invalid;
    for (e = d->items; e; e = e->next) {
        if (!e->selected) continue;
        if (!*result_name(d,e) || strlen(result_name(d,e)) >= (ULONG)d->namelen || ++count > 32768)
            goto invalid;
    }
    if (!count && d->classic && !classic_name(d,name)) goto invalid;
    if (!count && !d->classic && (strlen(d->name) >= (ULONG)d->namelen ||
        ((d->flags & DOSMODE) && !valid_dos(d->name)) ||
        strrchr(d->name,'\\') || strrchr(d->name,'/') || strrchr(d->name,':'))) goto invalid;
    d->accepted = d->done = TRUE;
    return;
invalid:
    d->error = TRUE;
}

static void activate(XFSL_DIALOG *d, LONG index, BOOL twice, BOOL add, FSLX_CALLBACK *bridge)
{
    ENTRY *e = at(d,index);
    if (!e || (d->classic && !*e->alias)) return;
    if (e->directory) navigate(d,e,NULL,bridge);
    else {
        select_entry(d,index,add);
        if (twice) accept(d);
    }
}

static void click(XFSL_DIALOG *d, WORD obj, EVNT *ev, FSLX_CALLBACK *bridge)
{
    OBJECT *t = d->ui.objects;
    WORD x, y;
    if (d->editing && (obj == FSOK || obj == FSDIRECT)) {
        apply_path(d,bridge);
        return;
    }
    d->editing = FALSE;
    if (obj >= F1NAME && obj <= F9NAME)
        activate(d,d->first+obj-F1NAME,ev->mclicks >= 2,ev->kstate & 7,bridge);
    else if (obj >= FS1STDRV && obj <= FSLSTDRV && !(t[obj].ob_state & DISABLED)) {
        char root[] = "A:\\";
        root[0] += obj-FS1STDRV;
        navigate(d,NULL,root,bridge);
    } else switch (obj) {
    case FCLSBOX: navigate(d,NULL,NULL,bridge); break;
    case FSOK: accept(d); break;
    case FSCANCEL: d->done = TRUE; break;
    case FUPAROW: if (d->first) d->first--; break;
    case FDNAROW: if (d->first+ROWS < d->count) d->first++; break;
    case FSVSLID: case FSVELEV:
        if (d->count > ROWS && mt_objc_offset(t,FSVSLID,&x,&y,d->ui.global)) {
            LONG pos = ev->my-y;
            if (pos < 0) pos = 0;
            if (pos > t[FSVSLID].ob_height) pos = t[FSVSLID].ob_height;
            d->first = pos*(d->count-ROWS)/t[FSVSLID].ob_height;
        }
        break;
    case FS_SORT:
        d->sort = (d->sort+1)%5;
        d->items = sorted(d->items,d->count,d->sort);
        d->focus = -1; d->first = 0;
        break;
    case FTITLE:
        if (d->mask[strlen(d->mask)+1] || d->mask != d->patterns) {
            const char *old = d->mask;
            d->mask += strlen(d->mask)+1;
            if (!*d->mask) d->mask = d->patterns;
            if (!browse(d,d->path,bridge)) d->mask = old;
        }
        break;
    case FSDIRECT:
        if (!*d->paths || ev->mclicks >= 2) edit_path(d);
        else {
            navigate(d,NULL,d->history,bridge);
            d->history += strlen(d->history)+1;
            if (!*d->history) d->history = d->paths;
        }
        break;
    }
}

static BOOL keyboard(XFSL_DIALOG *d, EVNT *ev, FSLX_CALLBACK *bridge)
{
    unsigned char ch = ev->key;
    WORD scan = (UWORD)ev->key>>8;
    char *input = d->editing ? d->input : d->name;
    unsigned n = strlen(input);
    unsigned limit = d->editing ? sizeof(d->input) : sizeof(d->name);
    ENTRY *e = at(d,d->focus);
    if (ch == 9) {
        if (d->editing) apply_path(d,bridge);
        else edit_path(d);
    } else if (ch == 27 && d->editing) d->editing = FALSE;
    else if (ch == 27) d->done = TRUE;
    else if (ch == 13 || ch == 10) {
        if (d->editing) apply_path(d,bridge);
        else if (e && e->directory) navigate(d,e,NULL,bridge);
        else accept(d);
    } else if (scan == 0x48 || scan == 0x50) {
        LONG index = d->focus < 0 ? 0 : d->focus+(scan == 0x48 ? -1 : 1);
        select_entry(d,index,ev->kstate & 7);
    } else if (ch == 8 && !n) { if (!d->editing) navigate(d,NULL,NULL,bridge); }
    else if (ch == 8 || ch == 127 || (ch >= 32 && !(ev->kstate & 12))) {
        if (!d->editing) { d->focus = -1; clear_selection(d); }
        if (ch == 127) input[0] = 0;
        else if (ch == 8) {
            do n--; while (n && !(d->flags & DOSMODE) && (input[n]&0xc0) == 0x80);
            input[n] = 0;
        } else if (n+1 < limit) {
            if (ch >= 128 && !(d->flags & DOSMODE)) {
                char key[2] = {ch,0}, bytes[4];
                if (vfs_atari_to_utf8(key,bytes,sizeof(bytes)) < 0 || n+strlen(bytes) >= limit)
                    d->error = TRUE;
                else strcat(input,bytes);
            } else { input[n] = ch; input[n+1] = 0; }
        } else d->error = TRUE;
    } else return FALSE;
    return TRUE;
}

static BOOL service(XFSL_DIALOG *d, EVNT *ev, FSLX_CALLBACK *bridge)
{
    AESGLOBAL *g = d->ui.global;
    WORD obj, top, bits = ev->mwhich;
    WORD *m = ev->msg;
    if (bits & (MU_KEYBD|MU_BUTTON)) d->error = FALSE;
    if (!d->modal && (bits & MU_MESAG) && m[3] == d->handle) {
        GRECT rect = {m[4],m[5],m[6],m[7]};
        switch (m[0]) {
        case WM_CLOSED: d->done = TRUE; break;
        case WM_REDRAW: break;
        case WM_TOPPED: mt_wind_set_int(d->handle,WF_TOP,0,g); break;
        case WM_MOVED: mt_wind_set_grect(d->handle,WF_CURRXYWH,&rect,g); break;
        default: goto other;
        }
        ev->mwhich &= ~MU_MESAG;
    }
other:
    if (!d->done && (bits & MU_BUTTON) && (ev->mbutton & 1) &&
        (d->modal || mt_wind_find(ev->mx,ev->my,g) == d->handle)) {
        obj = mt_objc_find(d->ui.objects,0,8,ev->mx,ev->my,g);
        if (obj >= 0) {
            click(d,obj,ev,bridge);
            ev->mwhich &= ~MU_BUTTON;
        }
    }
    if (!d->done && (bits & MU_KEYBD) &&
        (d->modal || (mt_wind_get_int(0,WF_TOP,&top,g) && top == d->handle)) &&
        keyboard(d,ev,bridge)) ev->mwhich &= ~MU_KEYBD;
    if (!d->done && bits != ev->mwhich && !paint(d)) return FALSE;
    /* A caller waiting for button-down can immediately receive the same
     * press again. Complete each handled click before returning to it. */
    if ((bits & MU_BUTTON) && !(ev->mwhich & MU_BUTTON))
        return mt_evnt_button(1,1,0,NULL,NULL,NULL,NULL,g) > 0;
    return TRUE;
}

XFSL_DIALOG *aes_fslx_lookup(XFSL_DIALOG *dialog, uint32_t token, AESGLOBAL *g)
{
    XFSL_DIALOG *d;
    if (aes_application_session(g) < 0) return NULL;
    for (d = aes_app_context(g)->selectors; d; d = d->next)
        if (!d->busy && (token ? d->token == token : d == dialog)) return d;
    return NULL;
}

uint32_t aes_fslx_token(XFSL_DIALOG *d) { return d ? d->token : 0; }
WORD aes_fslx_capacity(XFSL_DIALOG *d, WORD path) { return path ? d->pathlen : d->namelen; }

static void destroy(XFSL_DIALOG *d)
{
    release(d->items);
    if (d->lists) aes_resource_discard(d->lists);
    aes_resource_discard(d);
}

void aes_fslx_reset(AESGLOBAL *g)
{
    AES_APP_CONTEXT *app = aes_app_context(g);
    while (app->selectors) {
        XFSL_DIALOG *d = app->selectors;
        app->selectors = d->next;
        destroy(d);
    }
}

WORD mt_fslx_close(XFSL_DIALOG *dialog, AESGLOBAL *g)
{
    XFSL_DIALOG *d = aes_fslx_lookup(dialog,0,g), **link;
    if (!d) return 0;
    if (d->opened && !mt_wind_close(d->handle,g)) return 0;
    d->opened = FALSE;
    if (!d->modal && !mt_wind_delete(d->handle,g)) return 0;
    link = &aes_app_context(g)->selectors;
    while (*link != d) link = &(*link)->next;
    *link = d->next;
    destroy(d);
    return 1;
}

WORD mt_fslx_getnxtfile(XFSL_DIALOG *dialog, char *name, AESGLOBAL *g)
{
    XFSL_DIALOG *d = aes_fslx_lookup(dialog,0,g);
    if (!d || !name || !d->cursor) return 0;
    strcpy(name,result_name(d,d->cursor));
    do d->cursor = d->cursor->next; while (d->cursor && !d->cursor->selected);
    return 1;
}

static void publish(XFSL_DIALOG *d, char *path, char *name, WORD *button,
                    WORD *nfiles, WORD *sort, char **pattern)
{
    WORD more = 0;
    char converted[LEN_ZFNAME];
    ENTRY *e;
    if (d->accepted || d->classic) {
        strcpy(path,d->classic ? d->shortpath : d->path);
        if (d->classic) strcat(path,d->mask);
        for (e = d->items; e && !e->selected; e = e->next) {}
        /* Classic cancellation may publish a changed folder. An unfinished
         * edit must never exceed the legacy 13-byte selection field. */
        if (e) strcpy(name,result_name(d,e));
        else if (!d->classic) strcpy(name,d->name);
        else if (classic_name(d,converted)) strcpy(name,converted);
        if (e && d->accepted) {
            for (e = e->next; e; e = e->next) if (e->selected) {
                if (!more) d->cursor = e;
                more++;
            }
        }
    }
    if (button) *button = d->accepted;
    if (nfiles) *nfiles = more;
    if (sort) *sort = d->sort;
    if (pattern) *pattern = d->source ? (char *)d->source+(d->mask-d->patterns) : NULL;
}

WORD aes_fslx_event(XFSL_DIALOG *dialog, EVNT *ev, char *path, char *name, WORD *button,
                    WORD *nfiles, WORD *sort, char **pattern, AESGLOBAL *g, FSLX_CALLBACK *bridge)
{
    XFSL_DIALOG *d = aes_fslx_lookup(dialog,0,g);
    if (!d || d->modal || !d->opened || d->done || !ev || !path || !name) return 0;
    d->busy = TRUE;
    aes_app_context(g)->selector_busy++;
    if (!service(d,ev,bridge) || d->interrupted) {
        d->done = TRUE; d->accepted = FALSE;
    }
    aes_app_context(g)->selector_busy--;
    d->busy = FALSE;
    if (d->done) publish(d,path,name,button,nfiles,sort,pattern);
    return !d->done;
}

WORD mt_fslx_evnt(XFSL_DIALOG *dialog, EVNT *ev, char *path, char *name,
                  WORD *button, WORD *nfiles, WORD *sort, char **pattern, AESGLOBAL *g)
{
    return aes_fslx_event(dialog,ev,path,name,button,nfiles,sort,pattern,g,NULL);
}

static BOOL run_modal(XFSL_DIALOG *d, FSLX_CALLBACK *bridge)
{
    AESGLOBAL *g = d->ui.global;
    BOOL ok = aes_fsel_begin(&d->ui) && paint(d);
    while (ok && !d->done && !d->interrupted) {
        EVNT ev = {0};
        ev.mwhich = mt_evnt_multi_16(MU_KEYBD|MU_BUTTON,2,1,1,0,0,0,0,0,0,0,0,0,0,
            ev.msg,0,&ev.mx,&ev.my,&ev.mbutton,&ev.kstate,&ev.key,&ev.mclicks,g);
        if (ev.mwhich <= 0) { ok = FALSE; break; }
        ok = service(d,&ev,bridge);
    }
    aes_fsel_end(&d->ui);
    return ok && d->ui.ok && !d->interrupted;
}

static BOOL window(XFSL_DIALOG *d, WORD x, WORD y)
{
    AESGLOBAL *g = d->ui.global;
    GRECT rect, work = {0,0,d->ui.objects->ob_width,d->ui.objects->ob_height};
    if (!mt_wind_calc_grect(WC_BORDER,KIND,&work,&rect,g)) return FALSE;
    rect.g_x = x < 0 ? (d->ui.metrics.width-rect.g_w)/2 : x;
    rect.g_y = y < 0 ? (d->ui.metrics.height-rect.g_h)/2 : y;
    d->handle = mt_wind_create_grect(KIND,&rect,g);
    if (d->handle <= 0) return FALSE;
    if (mt_wind_set_str(d->handle,WF_NAME,d->title,g) && mt_wind_open_grect(d->handle,&rect,g)) {
        d->opened = TRUE;
        if (paint(d)) return TRUE;
        mt_wind_close(d->handle,g);
    }
    mt_wind_delete(d->handle,g);
    return FALSE;
}

XFSL_DIALOG *aes_fslx_start(const char *title, WORD x, WORD y, WORD *handle,
    char *path, WORD pathlen, char *name, WORD namelen, const char *patterns,
    XFSL_FILTER filter, char *paths, WORD *sort, WORD flags, WORD *button,
    WORD *nfiles, char **pattern, AESGLOBAL *g, FSLX_CALLBACK *bridge, WORD modal)
{
    LONG p = length(path,pathlen,FALSE), n = length(name,namelen,FALSE), masks, history;
    AES_APP_CONTEXT *app;
    XFSL_DIALOG *d;
    WORD setting = 0;
    if (handle) *handle = 0;
    if (button) *button = 0;
    if (nfiles) *nfiles = 0;
    if (pattern) *pattern = NULL;
    if (aes_application_session(g) < 0 || p < 4 || p > VFS_PATH_MAX || n < 1 ||
        n > VFS_NAME_MAX || path[1] != ':' || path[2] != '\\' || path[p-2] != '\\' ||
        (title && length(title,128,FALSE) < 0) || (sort && (*sort < -1 || *sort > 4))) return NULL;
    app = aes_app_context(g);
    d = aes_temporary_alloc(sizeof(*d),g);
    if (!d) return NULL;
    memset(d,0,sizeof(*d));
    app->selector_busy++;
    d->source = patterns && *patterns ? patterns : NULL;
    if (!d->source) patterns = "*\0";
    if (!paths) paths = "\0";
    masks = length(patterns,32767,TRUE); history = length(paths,32767,TRUE);
    if (masks < 0 || history < 0 || !aes_fsel_prepare(&d->ui,g)) goto fail;
    d->lists = aes_temporary_alloc(masks+history,g);
    if (!d->lists) goto fail;
    memcpy(d->lists,patterns,masks); memcpy(d->lists+masks,paths,history);
    d->mask = d->patterns = d->lists;
    d->history = d->paths = d->lists+masks;
    d->classic = modal == FSLX_CLASSIC; d->modal = modal != FSLX_WINDOW;
    d->flags = flags; d->filter = filter; d->routine = bridge ? bridge->routine : 0;
    d->pathlen = pathlen; d->namelen = namelen;
    d->sort = sort && *sort != SORTDEFAULT ? *sort : SORTBYNAME;
    if ((flags & DOSMODE) && aes_state_read(SETTINGS,&setting,sizeof(setting)) == sizeof(setting))
        d->display = setting & SHOW8P3;
    strcpy(d->title,title ? title : rs_fstr[ITEMSLCT]);
    if (d->classic) {
        if (vfs_atari_to_utf8(name,d->name,sizeof(d->name)) < 0) goto fail;
    } else strcpy(d->name,name);
    if (d->classic || (d->flags & DOSMODE)) {
        ENTRY *e;
        if (!alias_path(d,path,bridge)) goto fail;
        for (e = d->items; e; e = e->next)
            if (!e->directory && *e->alias && !compare(e->alias,name)) {
                strcpy(d->name,e->name);
                e->selected = TRUE;
                break;
            }
    } else if (!browse(d,path,bridge)) goto fail;
    if (modal) {
        if (!run_modal(d,bridge)) goto fail;
        publish(d,path,name,button,nfiles,sort,pattern);
    } else {
        if (!window(d,x,y)) goto fail;
        if (handle) *handle = d->handle;
    }
    do d->token = ++app->selector_serial; while (!d->token);
    d->next = app->selectors; app->selectors = d;
    app->selector_busy--;
    return d;
fail:
    app->selector_busy--;
    destroy(d);
    return NULL;
}

XFSL_DIALOG *mt_fslx_open(const char *title, WORD x, WORD y, WORD *handle,
    char *path, WORD pathlen, char *name, WORD namelen, const char *patterns,
    XFSL_FILTER filter, char *paths, WORD sort, WORD flags, AESGLOBAL *g)
{
    return aes_fslx_start(title,x,y,handle,path,pathlen,name,namelen,patterns,filter,
                          paths,&sort,flags,NULL,NULL,NULL,g,NULL,FSLX_WINDOW);
}

XFSL_DIALOG *mt_fslx_do(const char *title, char *path, WORD pathlen, char *name,
    WORD namelen, const char *patterns, XFSL_FILTER filter, char *paths, WORD *sort,
    WORD flags, WORD *button, WORD *nfiles, char **pattern, AESGLOBAL *g)
{
    return aes_fslx_start(title,-1,-1,NULL,path,pathlen,name,namelen,patterns,filter,
                          paths,sort,flags,button,nfiles,pattern,g,NULL,FSLX_MODAL);
}

WORD mt_fslx_set_flags(WORD flags, WORD *old, AESGLOBAL *g)
{
    LONG fd, size, result;
    WORD previous = 0;
    if (aes_application_session(g) < 0 || (flags & ~SHOW8P3)) return 0;
    fd = aes_state_open(SETTINGS,TRUE);
    if (fd < 0) return 0;
    size = aes_state_read_file(fd,&previous,sizeof(previous));
    result = size == 0 || size == sizeof(previous) ?
        aes_state_write_file(fd,&flags,sizeof(flags)) : ERANGE;
    if (aes_state_close(fd,result)) return 0;
    if (old) *old = previous;
    return 1;
}
