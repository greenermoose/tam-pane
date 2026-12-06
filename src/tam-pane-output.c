/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Apply a complete wlr output-management configuration. */
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"

#define LIMIT 32
struct mode { struct zwlr_output_mode_v1 *obj; int w, h, refresh; bool finished; };
struct head { struct zwlr_output_head_v1 *obj; char name[128]; bool finished; struct mode modes[128]; size_t count; };
struct app { struct zwlr_output_manager_v1 *manager; struct head heads[LIMIT]; size_t count; uint32_t serial; bool done, overflow; int result; };
struct request { char name[128]; int enabled, w, h, refresh, x, y, transform; double scale; };
static void mode_size(void *d, struct zwlr_output_mode_v1 *o, int32_t w, int32_t h) { (void)o; struct mode *m=d; m->w=w; m->h=h; }
static void mode_refresh(void *d, struct zwlr_output_mode_v1 *o, int32_t r) { (void)o; ((struct mode *)d)->refresh=r; }
static void mode_preferred(void *d, struct zwlr_output_mode_v1 *o) { (void)d; (void)o; }
static void mode_finished(void *d, struct zwlr_output_mode_v1 *o) { (void)o; ((struct mode *)d)->finished=true; }
static const struct zwlr_output_mode_v1_listener mode_listener={mode_size,mode_refresh,mode_preferred,mode_finished};
static void head_name(void *d, struct zwlr_output_head_v1 *o, const char *s) { (void)o; snprintf(((struct head *)d)->name,128,"%s",s); }
static void head_description(void *d, struct zwlr_output_head_v1 *o, const char *s) { (void)d;(void)o;(void)s; }
static void head_phys(void *d, struct zwlr_output_head_v1 *o, int32_t w, int32_t h) { (void)d;(void)o;(void)w;(void)h; }
static void head_mode(void *d, struct zwlr_output_head_v1 *o, struct zwlr_output_mode_v1 *m) { (void)o; struct head *h=d; if(h->count>=128) { zwlr_output_mode_v1_destroy(m); return; } struct mode *v=&h->modes[h->count++]; v->obj=m; zwlr_output_mode_v1_add_listener(m,&mode_listener,v); }
static void head_enabled(void *d, struct zwlr_output_head_v1 *o, int32_t x) { (void)d;(void)o;(void)x; }
static void head_current(void *d, struct zwlr_output_head_v1 *o, struct zwlr_output_mode_v1 *m) { (void)d;(void)o;(void)m; }
static void head_position(void *d, struct zwlr_output_head_v1 *o, int32_t x, int32_t y) { (void)d;(void)o;(void)x;(void)y; }
static void head_transform(void *d, struct zwlr_output_head_v1 *o, int32_t x) { (void)d;(void)o;(void)x; }
static void head_scale(void *d, struct zwlr_output_head_v1 *o, wl_fixed_t x) { (void)d;(void)o;(void)x; }
static void head_finished(void *d, struct zwlr_output_head_v1 *o) { (void)o; ((struct head *)d)->finished=true; }
static void head_string(void *d, struct zwlr_output_head_v1 *o, const char *s) { (void)d;(void)o;(void)s; }
static void head_adaptive(void *d, struct zwlr_output_head_v1 *o, uint32_t x) { (void)d;(void)o;(void)x; }
static const struct zwlr_output_head_v1_listener head_listener={head_name,head_description,head_phys,head_mode,head_enabled,head_current,head_position,head_transform,head_scale,head_finished,head_string,head_string,head_string,head_adaptive};
static void manager_head(void *d, struct zwlr_output_manager_v1 *o, struct zwlr_output_head_v1 *h) { (void)o; struct app *a=d; if(a->count>=LIMIT) { a->overflow=true; zwlr_output_head_v1_destroy(h); return; } struct head *v=&a->heads[a->count++]; v->obj=h; zwlr_output_head_v1_add_listener(h,&head_listener,v); }
static void manager_done(void *d, struct zwlr_output_manager_v1 *o, uint32_t serial) { (void)o; struct app *a=d; a->serial=serial; a->done=true; }
static void manager_finished(void *d, struct zwlr_output_manager_v1 *o) { (void)o; ((struct app *)d)->result=-1; }
static const struct zwlr_output_manager_v1_listener manager_listener={manager_head,manager_done,manager_finished};
static void global(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) { struct app *a=d; if(!strcmp(i,zwlr_output_manager_v1_interface.name) && !a->manager) { a->manager=wl_registry_bind(r,n,&zwlr_output_manager_v1_interface,v<4?v:4); zwlr_output_manager_v1_add_listener(a->manager,&manager_listener,a); } }
static void removed(void *d, struct wl_registry *r, uint32_t n) { (void)d;(void)r;(void)n; }
static const struct wl_registry_listener registry_listener={global,removed};
static void succeeded(void *d, struct zwlr_output_configuration_v1 *c) { (void)c; ((struct app *)d)->result=1; }
static void failed(void *d, struct zwlr_output_configuration_v1 *c) { (void)c; ((struct app *)d)->result=-1; }
static const struct zwlr_output_configuration_v1_listener config_listener={succeeded,failed,failed};
int main(int argc, char **argv) {
 struct request req[LIMIT]={0}; size_t count=0; int enabled=0;
 /* Each argument is name,enabled,width,height,refresh-mHz,x,y,scale,transform. */
 if(argc<2 || argc>LIMIT+1) { fprintf(stderr,"usage: %s name,enabled,width,height,refresh_mHz,x,y,scale,transform ...\n",argv[0]); return 2; }
 for(int i=1;i<argc;i++) { struct request *r=&req[count++]; char tail; if(sscanf(argv[i],"%127[^,],%d,%d,%d,%d,%d,%d,%lf,%d%c",r->name,&r->enabled,&r->w,&r->h,&r->refresh,&r->x,&r->y,&r->scale,&r->transform,&tail)!=9 || strspn(r->name,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")!=strlen(r->name) || (r->enabled!=0&&r->enabled!=1) || !isfinite(r->scale) || r->scale<0.5 || r->scale>4 || r->transform<0 || r->transform>7 || r->x < -32768 || r->x > 32768 || r->y < -32768 || r->y > 32768 || (r->enabled && (r->w<320 || r->w>16384 || r->h<200 || r->h>16384 || r->refresh<20000 || r->refresh>1000000))) { fputs("invalid output request\n",stderr); return 2; } enabled+=r->enabled; for(size_t j=0;j+1<count;j++) if(!strcmp(req[j].name,r->name)) { fputs("duplicate output\n",stderr); return 2; } }
 if(!enabled) { fputs("all outputs disabled\n",stderr); return 2; }
 alarm(5); struct app a={0}; struct wl_display *display=wl_display_connect(NULL); if(!display) { fputs("cannot connect to Wayland\n",stderr); return 1; } struct wl_registry *registry=wl_display_get_registry(display); wl_registry_add_listener(registry,&registry_listener,&a);
 if(wl_display_roundtrip(display)<0 || !a.manager || wl_display_roundtrip(display)<0 || !a.done || a.overflow || a.count!=count) { fputs("output list unavailable or changed\n",stderr); return 1; }
 struct zwlr_output_configuration_v1 *c=zwlr_output_manager_v1_create_configuration(a.manager,a.serial); zwlr_output_configuration_v1_add_listener(c,&config_listener,&a);
 for(size_t i=0;i<a.count;i++) { struct head *h=&a.heads[i]; struct request *r=NULL; for(size_t j=0;j<count;j++) if(!strcmp(h->name,req[j].name)) r=&req[j]; if(!r || h->finished) { fputs("output list changed\n",stderr); return 1; } if(!r->enabled) { zwlr_output_configuration_v1_disable_head(c,h->obj); continue; } struct zwlr_output_configuration_head_v1 *ch=zwlr_output_configuration_v1_enable_head(c,h->obj); struct mode *mode=NULL; for(size_t j=0;j<h->count;j++) if(!h->modes[j].finished && h->modes[j].w==r->w && h->modes[j].h==r->h && abs(h->modes[j].refresh-r->refresh)<=10) { mode=&h->modes[j]; break; } if(mode) zwlr_output_configuration_head_v1_set_mode(ch,mode->obj); else zwlr_output_configuration_head_v1_set_custom_mode(ch,r->w,r->h,r->refresh); zwlr_output_configuration_head_v1_set_position(ch,r->x,r->y); zwlr_output_configuration_head_v1_set_scale(ch,wl_fixed_from_double(r->scale)); zwlr_output_configuration_head_v1_set_transform(ch,r->transform); }
 zwlr_output_configuration_v1_apply(c); while(!a.result && wl_display_dispatch(display)>=0) {} if(a.result!=1) { fputs("output configuration rejected or stale\n",stderr); return 1; } zwlr_output_configuration_v1_destroy(c); wl_display_disconnect(display); return 0;
}
