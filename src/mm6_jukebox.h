/* [JB] The jukebox (mm6_jukebox.c): the title menu's JUKEBOX row. */
#ifndef MM6_JUKEBOX_H
#define MM6_JUKEBOX_H
#include <stdint.h>
#include <stdio.h>
void mm6_jukebox_register(void);
void mm6_jukebox_show(void);                            /* over the title; the title's music waits */
int mm6_jukebox_is_open(void);
void mm6_jukebox_title_frame(uint8_t pressed);          /* 3E:CEB9 while it is open: the new presses */
void mm6_jukebox_frame_end(void);                       /* host frame_end, before mm6_music_frame */
int mm6_jukebox_wide_paint(uint32_t *out, int width, int origin);   /* [WIDE] over a widescreen picture; out NULL: is it on the screen? */
/* the settings file (mm6_save.c): the queue, shuffle and repeat */
void mm6_jukebox_settings_begin(void);
void mm6_jukebox_settings_line(const char *line);
void mm6_jukebox_settings_write(FILE *f);
#endif
