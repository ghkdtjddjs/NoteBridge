#ifndef NOTEBRIDGE_MUPDF_IO_H
#define NOTEBRIDGE_MUPDF_IO_H

typedef struct { int b_page,c_page; float x0,y0,x1,y1,x,y; } Clip;
int mu_inspect(const char *path, int details);
int mu_save(const char *annotated,const char *target,const char *output,const Clip *clip);
#endif
