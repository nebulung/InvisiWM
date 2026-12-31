// SPDX-License-Identifier: GPL-2.0-or-later
// Scripted test client: commands on stdin, events on stdout.
#define _GNU_SOURCE
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <signal.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-client-protocol.h"
#include "keyboard-shortcuts-inhibit-client-protocol.h"
#include "primary-selection-client-protocol.h"
#include "wlr-layer-shell-client-protocol.h"
#include "wlr-foreign-toplevel-client-protocol.h"
#include "wlr-output-management-client-protocol.h"
#include "ext-session-lock-client-protocol.h"
#include "idle-inhibit-client-protocol.h"
#include "pointer-constraints-client-protocol.h"
#include "xdg-activation-client-protocol.h"
static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm;
static struct xdg_wm_base *wm; static struct wl_seat *seat; static struct zxdg_decoration_manager_v1 *deco; static struct zwp_primary_selection_device_manager_v1 *psm; static struct zwp_keyboard_shortcuts_inhibit_manager_v1 *inhib; static struct zwlr_layer_shell_v1 *lsh; static struct wl_registry *reg; static uint32_t ftm_name, om_name; static struct wl_output *out; static struct ext_session_lock_manager_v1 *slm; static struct zwp_idle_inhibit_manager_v1 *iim; static struct zwp_pointer_constraints_v1 *pcm; static struct xdg_activation_v1 *xact;
struct win { struct wl_surface *s; struct xdg_surface *x; struct xdg_toplevel *t; struct xdg_popup *p; int w,h; bool want; const char *name; };
static struct win top={.w=300,.h=200,.name="top"}, pop={.w=200,.h=150,.name="popup"};
#define LOG(...) (printf(__VA_ARGS__), fflush(stdout))
static struct wl_buffer *buf(int w,int h,uint32_t c){ int fd=memfd_create("b",0); size_t n=(size_t)w*h*4; if(ftruncate(fd,n))exit(2);
 uint32_t*d=mmap(0,n,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); for(size_t i=0;i<n/4;i++)d[i]=c; munmap(d,n);
 struct wl_shm_pool*p=wl_shm_create_pool(shm,fd,n); struct wl_buffer*b=wl_shm_pool_create_buffer(p,0,w,h,w*4,(c>>24?WL_SHM_FORMAT_XRGB8888:WL_SHM_FORMAT_ARGB8888)); wl_shm_pool_destroy(p); close(fd); return b; }
static void xconf(void*d,struct xdg_surface*x,uint32_t ser){ struct win*w=d; xdg_surface_ack_configure(x,ser); LOG("%s configure %dx%d\n",w->name,w->w,w->h);
 if(w->want){ wl_surface_attach(w->s,buf(w->w,w->h,w==&top?0xff3366aa:0xffaa6633),0,0); wl_surface_damage(w->s,0,0,9999,9999);} wl_surface_commit(w->s);} 
static const struct xdg_surface_listener xl={xconf};
static void tconf(void*d,struct xdg_toplevel*t,int w,int h,struct wl_array*st){ if(w>0)top.w=w; if(h>0)top.h=h; uint32_t*s; char o[99]=""; wl_array_for_each(s,st)sprintf(o+strlen(o)," %u",*s); LOG("top states%s\n",o);} 
static void tclose(void*d,struct xdg_toplevel*t){exit(0);} static void tb(void*d,struct xdg_toplevel*t,int w,int h){} static void tc(void*d,struct xdg_toplevel*t,struct wl_array*a){}
static const struct xdg_toplevel_listener tl={tconf,tclose,tb,tc};
static void pconf(void*d,struct xdg_popup*p,int x,int y,int w,int h){pop.w=w;pop.h=h;LOG("popup at %d,%d %dx%d\n",x,y,w,h);} static void pdone(void*d,struct xdg_popup*p){LOG("popup done\n");xdg_popup_destroy(pop.p);xdg_surface_destroy(pop.x);wl_surface_destroy(pop.s);} static void prep(void*d,struct xdg_popup*p,uint32_t t){LOG("popup repositioned %u\n",t);} 
static const struct xdg_popup_listener pl={pconf,pdone,prep};
// Drag and drop. The text offered is the client's title.
static struct wl_data_device_manager *ddm; static struct wl_data_device *dd; static struct wl_data_offer *dnd; static uint32_t press_serial; static const char *me="tc";
static void readback(const char*what,int fd){fflush(stdout);if(fork()==0){char b[200];size_t n=0;ssize_t k;while(n<sizeof(b)-1&&(k=read(fd,b+n,sizeof(b)-1-n))>0)n+=k;b[n]=0;LOG("%s got \"%s\"\n",what,b);_exit(0);}close(fd);}
static void st(void*d,struct wl_data_source*s,const char*m){} static void ssend(void*d,struct wl_data_source*s,const char*m,int fd){if(write(fd,me,strlen(me))<0)LOG("write failed\n");close(fd);} static void scan(void*d,struct wl_data_source*s){LOG("drag canceled\n");wl_data_source_destroy(s);} 
static void sdrop(void*d,struct wl_data_source*s){LOG("drag dropped\n");} static void sfin(void*d,struct wl_data_source*s){LOG("drag finished\n");wl_data_source_destroy(s);} static void sact(void*d,struct wl_data_source*s,uint32_t a){}
static const struct wl_data_source_listener dsl={st,ssend,scan,sdrop,sfin,sact};
static void doff(void*d,struct wl_data_device*x,struct wl_data_offer*o){} 
static void dent(void*d,struct wl_data_device*x,uint32_t ser,struct wl_surface*f,wl_fixed_t a,wl_fixed_t b,struct wl_data_offer*o){LOG("dnd enter %.0f,%.0f\n",wl_fixed_to_double(a),wl_fixed_to_double(b));dnd=o;if(o){wl_data_offer_accept(o,ser,"text/plain");wl_data_offer_set_actions(o,1,1);}}
static void dlea(void*d,struct wl_data_device*x){LOG("dnd leave\n");dnd=0;} static void dmot(void*d,struct wl_data_device*x,uint32_t t,wl_fixed_t a,wl_fixed_t b){LOG("dnd motion %.0f,%.0f\n",wl_fixed_to_double(a),wl_fixed_to_double(b));}
static void ddro(void*d,struct wl_data_device*x){int p[2];LOG("dnd drop\n");if(!dnd||pipe(p))return;wl_data_offer_receive(dnd,"text/plain",p[1]);wl_display_flush(dpy);close(p[1]);readback("dnd",p[0]);wl_data_offer_finish(dnd);wl_data_offer_destroy(dnd);dnd=0;}
static struct wl_data_offer *clip; static void dsel(void*d,struct wl_data_device*x,struct wl_data_offer*o){LOG("clipboard %s\n",o?"offered":"empty");clip=o;}
/* "pasteimage": how long the PNG on the clipboard is, and that it is one. */
static void pasteimage(void){int p[2];if(!clip||pipe(p)){LOG("nothing to paste\n");return;}wl_data_offer_receive(clip,"image/png",p[1]);wl_display_flush(dpy);close(p[1]);fflush(stdout);if(fork()==0){char b[4096];size_t n=0;ssize_t k;bool png=false;while((k=read(p[0],b,sizeof(b)))>0){if(!n)png=k>4&&!memcmp(b,"\x89PNG",4);n+=k;}LOG("image %s %zu\n",png?"png":"other",n);_exit(0);}close(p[0]);}
 static const struct wl_data_device_listener ddl={doff,dent,dlea,dmot,ddro,dsel};
static void drag(uint32_t serial){struct wl_data_source*q=wl_data_device_manager_create_data_source(ddm);wl_data_source_add_listener(q,&dsl,0);wl_data_source_offer(q,"text/plain");wl_data_source_set_actions(q,1);
 struct wl_surface*i=wl_compositor_create_surface(comp);wl_data_device_start_drag(dd,q,top.s,i,serial);wl_surface_attach(i,buf(40,40,0xff33cc33),0,0);wl_surface_damage(i,0,0,99,99);wl_surface_commit(i);} 
// Primary selection: "select" offers the title, a middle click pastes.
static struct zwp_primary_selection_device_v1 *psd; static struct zwp_primary_selection_offer_v1 *prim;
static void pssend(void*d,struct zwp_primary_selection_source_v1*s,const char*m,int fd){if(write(fd,me,strlen(me))<0)LOG("write failed\n");close(fd);} static void pscan(void*d,struct zwp_primary_selection_source_v1*s){LOG("selection replaced\n");zwp_primary_selection_source_v1_destroy(s);}
static const struct zwp_primary_selection_source_v1_listener psl={pssend,pscan};
static void pdoff(void*d,struct zwp_primary_selection_device_v1*x,struct zwp_primary_selection_offer_v1*o){} static void pdsel(void*d,struct zwp_primary_selection_device_v1*x,struct zwp_primary_selection_offer_v1*o){LOG("primary %s\n",o?"offered":"empty");prim=o;}
static const struct zwp_primary_selection_device_v1_listener pdl={pdoff,pdsel};
static void paste(void){int p[2];if(!prim||pipe(p)){LOG("nothing to paste\n");return;}zwp_primary_selection_offer_v1_receive(prim,"text/plain",p[1]);wl_display_flush(dpy);close(p[1]);readback("paste",p[0]);}
static void ping(void*d,struct xdg_wm_base*b,uint32_t s){xdg_wm_base_pong(b,s);} static const struct xdg_wm_base_listener wl={ping};
static void pe(void*d,struct wl_pointer*p,uint32_t s,struct wl_surface*f,wl_fixed_t x,wl_fixed_t y){LOG("ptr enter %.0f,%.0f\n",wl_fixed_to_double(x),wl_fixed_to_double(y));}
static void ple(void*d,struct wl_pointer*p,uint32_t s,struct wl_surface*f){LOG("ptr leave\n");}
static void pm(void*d,struct wl_pointer*p,uint32_t t,wl_fixed_t x,wl_fixed_t y){LOG("ptr motion %.0f,%.0f\n",wl_fixed_to_double(x),wl_fixed_to_double(y));}
static void pb(void*d,struct wl_pointer*p,uint32_t s,uint32_t t,uint32_t b,uint32_t st){if(st)press_serial=s;LOG("ptr button %u %u\n",b,st);if(b==274&&st)paste();}
static void pa(void*d,struct wl_pointer*p,uint32_t t,uint32_t a,wl_fixed_t v){} static void pf(void*d,struct wl_pointer*p){} static void pas(void*d,struct wl_pointer*p,uint32_t a){} static void past(void*d,struct wl_pointer*p,uint32_t t,uint32_t a){} static void pad(void*d,struct wl_pointer*p,uint32_t a,int32_t v){}
static const struct wl_pointer_listener ptl={pe,ple,pm,pb,pa,pf,pas,past,pad};
static struct xkb_context*xc; static struct xkb_keymap*xm; static struct xkb_state*xs;
static void km(void*d,struct wl_keyboard*k,uint32_t f,int fd,uint32_t s){char*m=mmap(0,s,PROT_READ,MAP_PRIVATE,fd,0);close(fd);if(!xc)xc=xkb_context_new(0);xkb_state_unref(xs);xkb_keymap_unref(xm);xm=xkb_keymap_new_from_string(xc,m,XKB_KEYMAP_FORMAT_TEXT_V1,0);xs=xkb_state_new(xm);munmap(m,s);LOG("keymap");for(xkb_layout_index_t i=0;i<xkb_keymap_num_layouts(xm);i++)LOG(" [%s]",xkb_keymap_layout_get_name(xm,i));LOG("\n");} static void ke(void*d,struct wl_keyboard*k,uint32_t s,struct wl_surface*f,struct wl_array*a){LOG("kbd enter\n");} static void kl(void*d,struct wl_keyboard*k,uint32_t s,struct wl_surface*f){LOG("kbd leave\n");}
static void kk(void*d,struct wl_keyboard*k,uint32_t s,uint32_t t,uint32_t c,uint32_t st){char n[64]="";if(xs)xkb_keysym_get_name(xkb_state_key_get_one_sym(xs,c+8),n,sizeof(n));LOG("key %u %u %s\n",c,st,n);} static void kmod(void*d,struct wl_keyboard*k,uint32_t s,uint32_t a,uint32_t b,uint32_t c,uint32_t g){if(xs)xkb_state_update_mask(xs,a,b,c,0,0,g);} static void kr(void*d,struct wl_keyboard*k,int32_t r,int32_t dl){LOG("repeat %d a second after %d ms\n",r,dl);}
static const struct wl_keyboard_listener kbl={km,ke,kl,kk,kmod,kr};
static struct wl_pointer *ptr;
static void caps(void*d,struct wl_seat*s,uint32_t c){static bool K; if((c&1)&&!ptr){ptr=wl_seat_get_pointer(s);wl_pointer_add_listener(ptr,&ptl,0);} if((c&2)&&!K){K=1;wl_keyboard_add_listener(wl_seat_get_keyboard(s),&kbl,0);}}
static void sn(void*d,struct wl_seat*s,const char*n){} static const struct wl_seat_listener sl={caps,sn};
static void glob(void*d,struct wl_registry*r,uint32_t n,const char*i,uint32_t v){
#define B(I,ptr,ver) if(!strcmp(i,I.name)) ptr=wl_registry_bind(r,n,&I,v<ver?v:ver)
 B(wl_compositor_interface,comp,4); B(wl_shm_interface,shm,1); B(wl_seat_interface,seat,5); B(xdg_wm_base_interface,wm,3); B(zwp_primary_selection_device_manager_v1_interface,psm,1); B(wl_data_device_manager_interface,ddm,3); B(zxdg_decoration_manager_v1_interface,deco,1); B(zwp_keyboard_shortcuts_inhibit_manager_v1_interface,inhib,1); B(zwlr_layer_shell_v1_interface,lsh,4); if(!strcmp(i,zwlr_foreign_toplevel_manager_v1_interface.name))ftm_name=n; if(!strcmp(i,zwlr_output_manager_v1_interface.name))om_name=n; B(ext_session_lock_manager_v1_interface,slm,1); B(zwp_idle_inhibit_manager_v1_interface,iim,1); B(zwp_pointer_constraints_v1_interface,pcm,1); B(xdg_activation_v1_interface,xact,1); if(!out){B(wl_output_interface,out,1);} LOG("global %s\n",i);} 
/* A panel: layer-shell, along the top. */
static struct wl_surface *ps; static struct zwlr_layer_surface_v1 *pl_;
static void lconf(void*d,struct zwlr_layer_surface_v1*l,uint32_t ser,uint32_t w,uint32_t h){zwlr_layer_surface_v1_ack_configure(l,ser);LOG("panel configure %ux%u\n",w,h);wl_surface_attach(ps,buf(w?w:100,h?h:30,0xff222222),0,0);wl_surface_damage(ps,0,0,9999,9999);wl_surface_commit(ps);}
static void lclosed(void*d,struct zwlr_layer_surface_v1*l){LOG("panel closed\n");}
static const struct zwlr_layer_surface_v1_listener lsl={lconf,lclosed};
static void panel(int zone,int kbd){ps=wl_compositor_create_surface(comp);pl_=zwlr_layer_shell_v1_get_layer_surface(lsh,ps,0,ZWLR_LAYER_SHELL_V1_LAYER_TOP,"panel");zwlr_layer_surface_v1_add_listener(pl_,&lsl,0);zwlr_layer_surface_v1_set_size(pl_,0,30);zwlr_layer_surface_v1_set_anchor(pl_,1|4|8);zwlr_layer_surface_v1_set_exclusive_zone(pl_,zone);zwlr_layer_surface_v1_set_keyboard_interactivity(pl_,kbd);wl_surface_commit(ps);}
/* A taskbar: wlr-foreign-toplevel, bound on "taskbar". */
static struct zwlr_foreign_toplevel_manager_v1 *ftm;
struct tl { struct zwlr_foreign_toplevel_handle_v1 *h; char title[64], st[64]; struct tl *next; }; static struct tl *tls;
static void tl_title(void*d,struct zwlr_foreign_toplevel_handle_v1*h,const char*t){struct tl*x=d;snprintf(x->title,sizeof(x->title),"%s",t);}
static void tl_app(void*d,struct zwlr_foreign_toplevel_handle_v1*h,const char*a){}
static void tl_oe(void*d,struct zwlr_foreign_toplevel_handle_v1*h,struct wl_output*o){} static void tl_ol(void*d,struct zwlr_foreign_toplevel_handle_v1*h,struct wl_output*o){}
static const char *const tl_names[]={"maximized","minimized","activated","fullscreen"};
static void tl_state(void*d,struct zwlr_foreign_toplevel_handle_v1*h,struct wl_array*a){struct tl*x=d;uint32_t*v;x->st[0]=0;wl_array_for_each(v,a)if(*v<4)sprintf(x->st+strlen(x->st),"%s%s",x->st[0]?",":"",tl_names[*v]);}
static void tl_done(void*d,struct zwlr_foreign_toplevel_handle_v1*h){struct tl*x=d;LOG("toplevel %s [%s]\n",x->title,x->st);}
static void tl_closed(void*d,struct zwlr_foreign_toplevel_handle_v1*h){struct tl*x=d;LOG("toplevel %s closed\n",x->title);x->title[0]=0;}
static void tl_parent(void*d,struct zwlr_foreign_toplevel_handle_v1*h,struct zwlr_foreign_toplevel_handle_v1*p){}
static const struct zwlr_foreign_toplevel_handle_v1_listener tll={tl_title,tl_app,tl_oe,tl_ol,tl_state,tl_done,tl_closed,tl_parent};
static void ftm_top(void*d,struct zwlr_foreign_toplevel_manager_v1*m,struct zwlr_foreign_toplevel_handle_v1*h){struct tl*x=calloc(1,sizeof(*x));x->h=h;x->next=tls;tls=x;zwlr_foreign_toplevel_handle_v1_add_listener(h,&tll,x);}
static void ftm_fin(void*d,struct zwlr_foreign_toplevel_manager_v1*m){}
static const struct zwlr_foreign_toplevel_manager_v1_listener ftml={ftm_top,ftm_fin};
static struct zwlr_foreign_toplevel_handle_v1 *tl_find(const char*t){for(struct tl*x=tls;x;x=x->next)if(!strcmp(x->title,t))return x->h;LOG("no toplevel %s\n",t);return 0;}
/* Monitor set-up: wlr-output-management, bound on "outputs", v1. */
static uint32_t om_serial; static struct zwlr_output_manager_v1 *om; static struct zwlr_output_head_v1 *om_head;
static void oh_name(void*d,struct zwlr_output_head_v1*h,const char*n){if(!strcmp(n,"HEADLESS-1"))om_head=h;}
static void oh_str(void*d,struct zwlr_output_head_v1*h,const char*s){} static void oh_size(void*d,struct zwlr_output_head_v1*h,int32_t a,int32_t b){} static void oh_mode(void*d,struct zwlr_output_head_v1*h,struct zwlr_output_mode_v1*m){}
static void oh_int(void*d,struct zwlr_output_head_v1*h,int32_t a){} static void oh_fix(void*d,struct zwlr_output_head_v1*h,wl_fixed_t a){} static void oh_fin(void*d,struct zwlr_output_head_v1*h){}
static const struct zwlr_output_head_v1_listener ohl={oh_name,oh_str,oh_size,oh_mode,oh_int,(void*)oh_mode,oh_size,oh_int,oh_fix,oh_fin};
static void om_h(void*d,struct zwlr_output_manager_v1*m,struct zwlr_output_head_v1*h){zwlr_output_head_v1_add_listener(h,&ohl,0);}
static void om_done(void*d,struct zwlr_output_manager_v1*m,uint32_t s){om_serial=s;LOG("outputs done\n");} static void om_fin(void*d,struct zwlr_output_manager_v1*m){}
static const struct zwlr_output_manager_v1_listener oml={om_h,om_done,om_fin};
static void oc_ok(void*d,struct zwlr_output_configuration_v1*c){LOG("outputs applied\n");zwlr_output_configuration_v1_destroy(c);} static void oc_bad(void*d,struct zwlr_output_configuration_v1*c){LOG("outputs failed\n");zwlr_output_configuration_v1_destroy(c);}
static const struct zwlr_output_configuration_v1_listener ocl={oc_ok,oc_bad,oc_bad};
static void outconf(int on,int x,int y){struct zwlr_output_configuration_v1*c=zwlr_output_manager_v1_create_configuration(om,om_serial);zwlr_output_configuration_v1_add_listener(c,&ocl,0);if(on)zwlr_output_configuration_head_v1_set_position(zwlr_output_configuration_v1_enable_head(c,om_head),x,y);else zwlr_output_configuration_v1_disable_head(c,om_head);zwlr_output_configuration_v1_apply(c);}
/* A lock screen: ext-session-lock, on the first monitor. And an idle inhibitor on the window. */
static struct ext_session_lock_v1 *lk; static struct wl_surface *lks; static struct ext_session_lock_surface_v1 *lksf;
static struct zwp_idle_inhibitor_v1 *inh;
static struct zwp_locked_pointer_v1 *plk; static struct zwp_confined_pointer_v1 *pcf;
static void plk_on(void*d,struct zwp_locked_pointer_v1*l){LOG("pointer locked\n");} static void plk_off(void*d,struct zwp_locked_pointer_v1*l){LOG("pointer unlocked\n");}
static const struct zwp_locked_pointer_v1_listener plkl={plk_on,plk_off};
static void pcf_on(void*d,struct zwp_confined_pointer_v1*l){LOG("pointer confined\n");} static void pcf_off(void*d,struct zwp_confined_pointer_v1*l){LOG("pointer unconfined\n");}
static const struct zwp_confined_pointer_v1_listener pcfl={pcf_on,pcf_off};
static void lk_locked(void*d,struct ext_session_lock_v1*l){LOG("lock locked\n");} static void lk_fin(void*d,struct ext_session_lock_v1*l){LOG("lock finished\n");}
static const struct ext_session_lock_v1_listener lkl={lk_locked,lk_fin};
static uint32_t lkcol=0xff112233; /* seelock: see-through */
static void lks_conf(void*d,struct ext_session_lock_surface_v1*s,uint32_t ser,uint32_t w,uint32_t h){ext_session_lock_surface_v1_ack_configure(s,ser);wl_surface_attach(lks,buf(w,h,lkcol),0,0);wl_surface_damage(lks,0,0,9999,9999);wl_surface_commit(lks);LOG("lock configure %ux%u\n",w,h);}
static const struct ext_session_lock_surface_v1_listener lksl={lks_conf};
static void lock_on(void){lk=ext_session_lock_manager_v1_lock(slm);ext_session_lock_v1_add_listener(lk,&lkl,0);lks=wl_compositor_create_surface(comp);lksf=ext_session_lock_v1_get_lock_surface(lk,lks,out);ext_session_lock_surface_v1_add_listener(lksf,&lksl,0);}
static void gone(void*d,struct wl_registry*r,uint32_t n){} static const struct wl_registry_listener rl={glob,gone};
static struct xdg_positioner*positioner(int x,int y){struct xdg_positioner*q=xdg_wm_base_create_positioner(wm);xdg_positioner_set_size(q,200,150);xdg_positioner_set_anchor_rect(q,x,y,1,1);xdg_positioner_set_anchor(q,XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);xdg_positioner_set_gravity(q,XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);xdg_positioner_set_constraint_adjustment(q,1|2|4|8);return q;}
static struct zxdg_toplevel_decoration_v1 *decor;
static void decorate(void){if(deco){decor=zxdg_decoration_manager_v1_get_toplevel_decoration(deco,top.t);zxdg_toplevel_decoration_v1_set_mode(decor,2);}}
static void cmd(char*l){int a=0,b=0;char c[32]="",w[64]="";sscanf(l,"%31s %d %d",c,&a,&b);sscanf(l,"%*s %63s",w);
 if(!strcmp(c,"map")){top.want=1;xdg_toplevel_set_title(top.t,me);xdg_toplevel_set_app_id(top.t,me);/* unmapping forgets them */wl_surface_attach(top.s,0,0,0);wl_surface_commit(top.s);} 
 else if(!strcmp(c,"draw")){top.want=1;wl_surface_attach(top.s,buf(top.w,top.h,0xff3366aa),0,0);wl_surface_damage(top.s,0,0,9999,9999);wl_surface_commit(top.s);}
 else if(!strcmp(c,"unmap")){top.want=0;wl_surface_attach(top.s,0,0,0);wl_surface_commit(top.s);} 
 else if(!strcmp(c,"min"))xdg_toplevel_set_minimized(top.t); else if(!strcmp(c,"max"))xdg_toplevel_set_maximized(top.t); else if(!strcmp(c,"full"))xdg_toplevel_set_fullscreen(top.t,0);
 else if(!strcmp(c,"popup")){pop.want=1;pop.s=wl_compositor_create_surface(comp);pop.x=xdg_wm_base_get_xdg_surface(wm,pop.s);xdg_surface_add_listener(pop.x,&xl,&pop);struct xdg_positioner*q=positioner(a,b);pop.p=xdg_surface_get_popup(pop.x,top.x,q);xdg_popup_add_listener(pop.p,&pl,0);wl_surface_commit(pop.s);} 
 else if(!strcmp(c,"menu")){pop.want=1;pop.s=wl_compositor_create_surface(comp);pop.x=xdg_wm_base_get_xdg_surface(wm,pop.s);xdg_surface_add_listener(pop.x,&xl,&pop);pop.p=xdg_surface_get_popup(pop.x,top.x,positioner(a,b));xdg_popup_add_listener(pop.p,&pl,0);xdg_popup_grab(pop.p,seat,press_serial);wl_surface_commit(pop.s);}
 else if(!strcmp(c,"unmenu"))pdone(0,pop.p);
 else if(!strcmp(c,"geo")){xdg_surface_set_window_geometry(top.x,a,b,top.w-2*a,top.h-2*b);wl_surface_commit(top.s);}
 else if(!strcmp(c,"sub")){static struct win sub={.w=200,.h=150,.want=1,.name="sub"};sub.s=wl_compositor_create_surface(comp);sub.x=xdg_wm_base_get_xdg_surface(wm,sub.s);xdg_surface_add_listener(sub.x,&xl,&sub);sub.p=xdg_surface_get_popup(sub.x,pop.x,positioner(a,b));xdg_popup_add_listener(sub.p,&pl,0);wl_surface_commit(sub.s);}
 /* A new window, or popup, on the surface of the old one. The window asks for something before its first commit. (A popup must not: wlroots 0.19 aborts on an early reposition by itself.) */
 else if(!strcmp(c,"rewin")){/* rewin 1: hidden first, and decorated again */if(a){wl_surface_attach(top.s,0,0,0);wl_surface_commit(top.s);}if(decor)zxdg_toplevel_decoration_v1_destroy(decor);decor=0;xdg_toplevel_destroy(top.t);wl_surface_attach(top.s,0,0,0);top.t=xdg_surface_get_toplevel(top.x);xdg_toplevel_add_listener(top.t,&tl,0);xdg_toplevel_set_title(top.t,me);xdg_toplevel_set_app_id(top.t,me);xdg_toplevel_set_maximized(top.t);xdg_toplevel_unset_maximized(top.t);if(a)decorate();top.want=1;wl_surface_commit(top.s);}
 else if(!strcmp(c,"repop")){xdg_popup_destroy(pop.p);wl_surface_attach(pop.s,0,0,0);pop.p=xdg_surface_get_popup(pop.x,top.x,positioner(a,b));xdg_popup_add_listener(pop.p,&pl,0);wl_surface_commit(pop.s);}
 else if(!strcmp(c,"repos")){xdg_popup_reposition(pop.p,positioner(a,b),7);} 
 else if(!strcmp(c,"inhibit")){zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(inhib,top.s,seat);}
 else if(!strcmp(c,"drag"))drag(press_serial); else if(!strcmp(c,"baddrag"))drag(1);
 else if(!strcmp(c,"select")||!strcmp(c,"badselect")){if(!psm)LOG("no primary selection\n");else{struct zwp_primary_selection_source_v1*q=zwp_primary_selection_device_manager_v1_create_source(psm);zwp_primary_selection_source_v1_add_listener(q,&psl,0);zwp_primary_selection_source_v1_offer(q,"text/plain");zwp_primary_selection_device_v1_set_selection(psd,q,c[0]=='b'?1:press_serial);}}
 else if(!strcmp(c,"panel"))panel(a,b); else if(!strcmp(c,"unpanel")){zwlr_layer_surface_v1_destroy(pl_);wl_surface_destroy(ps);}
 else if(!strcmp(c,"lpopup")){pop.want=1;pop.s=wl_compositor_create_surface(comp);pop.x=xdg_wm_base_get_xdg_surface(wm,pop.s);xdg_surface_add_listener(pop.x,&xl,&pop);pop.p=xdg_surface_get_popup(pop.x,NULL,positioner(a,b));xdg_popup_add_listener(pop.p,&pl,0);zwlr_layer_surface_v1_get_popup(pl_,pop.p);wl_surface_commit(pop.s);}
 else if(!strcmp(c,"taskbar")){ftm=wl_registry_bind(reg,ftm_name,&zwlr_foreign_toplevel_manager_v1_interface,3);zwlr_foreign_toplevel_manager_v1_add_listener(ftm,&ftml,0);}
 else if(!strncmp(c,"tl",2)){struct zwlr_foreign_toplevel_handle_v1*h=tl_find(w);if(h){if(!strcmp(c,"tlact"))zwlr_foreign_toplevel_handle_v1_activate(h,seat);else if(!strcmp(c,"tlmin"))zwlr_foreign_toplevel_handle_v1_set_minimized(h);else if(!strcmp(c,"tlmax"))zwlr_foreign_toplevel_handle_v1_set_maximized(h);else if(!strcmp(c,"tlclose"))zwlr_foreign_toplevel_handle_v1_close(h);}}
 else if(!strcmp(c,"outputs")){om=wl_registry_bind(reg,om_name,&zwlr_output_manager_v1_interface,1);zwlr_output_manager_v1_add_listener(om,&oml,0);}
 else if(!strcmp(c,"pasteimage"))pasteimage();
 else if(!strcmp(c,"outturn")){struct zwlr_output_configuration_v1*q=zwlr_output_manager_v1_create_configuration(om,om_serial);zwlr_output_configuration_v1_add_listener(q,&ocl,0);struct zwlr_output_configuration_head_v1*h=zwlr_output_configuration_v1_enable_head(q,om_head);zwlr_output_configuration_head_v1_set_transform(h,a);zwlr_output_configuration_head_v1_set_scale(h,wl_fixed_from_int(b));zwlr_output_configuration_v1_apply(q);}
 else if(!strcmp(c,"outon"))outconf(1,a,b); else if(!strcmp(c,"outoff"))outconf(0,0,0);
 else if(!strcmp(c,"lock")||!strcmp(c,"seelock")){if(c[0]=='s')lkcol=0;lock_on();} else if(!strcmp(c,"unlock")){ext_session_lock_surface_v1_destroy(lksf);wl_surface_destroy(lks);ext_session_lock_v1_unlock_and_destroy(lk);}
 else if(!strcmp(c,"idleinhibit"))inh=zwp_idle_inhibit_manager_v1_create_inhibitor(iim,top.s); else if(!strcmp(c,"idleuninhibit"))zwp_idle_inhibitor_v1_destroy(inh);
 else if((!strcmp(c,"plock")||!strcmp(c,"pconfine"))&&!ptr)LOG("no pointer\n");
 else if(!strcmp(c,"activate"))xdg_activation_v1_activate(xact,w,top.s);
 else if(!strcmp(c,"plock")){plk=zwp_pointer_constraints_v1_lock_pointer(pcm,top.s,ptr,NULL,ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);zwp_locked_pointer_v1_add_listener(plk,&plkl,0);}
 else if(!strcmp(c,"pconfine")){pcf=zwp_pointer_constraints_v1_confine_pointer(pcm,top.s,ptr,NULL,ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);zwp_confined_pointer_v1_add_listener(pcf,&pcfl,0);}
 else if(!strcmp(c,"punlock")){if(plk)zwp_locked_pointer_v1_destroy(plk);if(pcf)zwp_confined_pointer_v1_destroy(pcf);plk=0;pcf=0;}
 else if(!strcmp(c,"sync")){wl_display_roundtrip(dpy);LOG("synced\n");return;}
 else if(!strcmp(c,"quit"))exit(0); LOG("did %s\n",c);} 
int main(int argc,char**argv){dpy=wl_display_connect(0);if(!dpy)return 3;struct wl_registry*r=reg=wl_display_get_registry(dpy);wl_registry_add_listener(r,&rl,0);wl_display_roundtrip(dpy);
 xdg_wm_base_add_listener(wm,&wl,0);if(seat)wl_seat_add_listener(seat,&sl,0);if(argc>1)me=argv[1];if(ddm&&seat){dd=wl_data_device_manager_get_data_device(ddm,seat);wl_data_device_add_listener(dd,&ddl,0);}if(psm&&seat){psd=zwp_primary_selection_device_manager_v1_get_device(psm,seat);zwp_primary_selection_device_v1_add_listener(psd,&pdl,0);}signal(SIGCHLD,SIG_IGN);
 top.s=wl_compositor_create_surface(comp);top.x=xdg_wm_base_get_xdg_surface(wm,top.s);xdg_surface_add_listener(top.x,&xl,&top);top.t=xdg_surface_get_toplevel(top.x);xdg_toplevel_add_listener(top.t,&tl,0);
 xdg_toplevel_set_title(top.t,argc>1?argv[1]:"tc");xdg_toplevel_set_app_id(top.t,argc>1?argv[1]:"tc");
 decorate();
 struct pollfd f[2]={{wl_display_get_fd(dpy),POLLIN},{0,POLLIN}};char line[200];size_t n=0;
 for(;;){wl_display_dispatch_pending(dpy);wl_display_flush(dpy);poll(f,2,-1);
  if(f[0].revents){if(wl_display_dispatch(dpy)<0){LOG("disconnected %d\n",wl_display_get_error(dpy));return 4;}}
  if(f[1].revents){char ch;if(read(0,&ch,1)<=0)return 0;if(ch=='\n'){line[n]=0;n=0;cmd(line);}else if(n<199)line[n++]=ch;}}}
