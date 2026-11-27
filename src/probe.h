#ifndef NOTEBRIDGE_PROBE_H
#define NOTEBRIDGE_PROBE_H

#include <stdio.h>
enum { W = 128, H = 96, MAX_PAGES = 4, MAX_NOTES = 8 };
typedef enum { HIGHLIGHT, TEXT, INK } Kind;
typedef struct {
    Kind kind;
    int rect[4], rgb[3], geometry[8]; /* PDF units, bottom-left origin */
    char memo[96];
} Note;
typedef struct {
    char title[96];
    int x, y, count;
    unsigned char pixels[H][W]; /* image space, top-left origin */
    Note notes[MAX_NOTES];
} Page;
typedef struct { int count; Page pages[MAX_PAGES]; } Document;
extern const char *const kind_name[];
int load_pdf(const char *path, Document *doc);
int save_pdf(const char *path, const Document *doc);
int match_page(const Page *base, const Document *target);
int roundtrip(const Document *old, Document *target);
typedef struct { int x0,y0,x1,y1,area; } Region;
typedef struct {
    int dx,dy,count,target;
    Region regions[64];
    unsigned char mask[H][W];
} Difference;
int flat_diff(const Document *a, const Document *b, const Document *c, Difference *out);
int review_pdf(const char *path, const Difference *diff);
#endif
