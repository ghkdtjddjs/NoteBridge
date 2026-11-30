#ifndef NOTEBRIDGE_IMAGE_MATCH_H
#define NOTEBRIDGE_IMAGE_MATCH_H

/* Small, owned grayscale index. The matcher has no PDF or OCR dependency. */
typedef struct {
    unsigned char *gray;
    int width,height;
    double page_width,page_height;
} NBImage;
typedef struct {
    double sx,sy,tx,ty; /* source page coordinates -> destination coordinates */
    double score;
    int valid;
} NBImageMatch;
int nb_image_init(NBImage *out,const unsigned char *pixels,int width,int height,
                  int stride,int channels,double page_width,double page_height);
void nb_image_drop(NBImage *image);
NBImageMatch nb_image_match(const NBImage *source,const NBImage *target);
#endif
