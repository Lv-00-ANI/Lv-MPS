/* Fault at the boundary: a pipe reader observes the physical send even if
 * the process dies before the runtime can obtain an application receipt. */
#include "runtime/outbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"failed %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static const lv_definition def={.id="send",.major=1,.codec=1,.semantics=2,.count=1,.methods={{"emit","target",1,1,true}}};
static int channel[2];
static lv_err start(void **p){*p=channel; return LV_OK;}
static lv_err stop(void *p){return p?LV_OK:E_INTERNAL;}
static lv_err valid(void *p,const lv_value *v){return p && v->len==0 ? LV_OK:E_INTERNAL;}
static lv_err emit(void *p,uint32_t method,const lv_value *in,const lv_value *state,const lv_value *dep,lv_result *out){
 (void)p;(void)method;(void)dep;out->output=*in;out->next=*state;return LV_OK;
}
static const lv_value_plugin plugin={LV_VALUE_ABI,&def,start,valid,emit,stop};
static uint64_t send_once(const lv_delivery *d,void *ctx){
 (void)ctx;REQUIRE(d->payload.len==1);REQUIRE(write(channel[1],d->payload.bytes,1)==1);_exit(77);
}
static uint64_t forbidden(const lv_delivery *d,void *ctx){(void)d;(void)ctx;abort();}
static lv_err pending(const lv_delivery *d,void *p){REQUIRE(d->operation==31 && d->resolution==RES_UNKNOWN && d->payload.bytes[0]==92);++*(int*)p;return LV_OK;}
static void run(const char *root,int recover){
 lv_arena *a=lv_arena_create(65536);lv_store_fs_io *fs=NULL;
 REQUIRE(a && lv_store_io_fs_open(a,root,&fs)==LV_OK);
 lv_route route={fs,11,12,13,1,send_once,forbidden,NULL};
 lv_cs *cs=lv_cs_create(a,2);REQUIRE(cs && lv_cs_set(cs,"target",1,"task")==LV_OK);
 lv_cell_spec sp={7,8,9,5,&def,cs,{LV_STATIC,NULL,&plugin},1,1};lv_cell *c=NULL;
 REQUIRE(lv_cell_create(&sp,&c)==LV_OK); REQUIRE(lv_cell_route(c,0,&route)==LV_OK);
 struct timespec now;REQUIRE(clock_gettime(CLOCK_MONOTONIC,&now)==0);
 lv_grant g={7,8,9,1,42,1,5,((uint64_t)now.tv_sec+60)*1000000000u,cs};
 lv_task_ref j={7,8,1,42,1,1};lv_plan plan={.mask=1};lv_value input={1,{92}};
 REQUIRE(lv_cell_bind(c,&g,0)==LV_OK && lv_cell_spawn(c,&j,&plan)==LV_OK);
 if(!recover){lv_cell_deliver(c,&j,1,0,&input,31);abort();}
 int count=0;REQUIRE(lv_delivery_pending(fs,pending,&count)==LV_OK && count==1);
 REQUIRE(lv_cell_deliver(c,&j,1,0,&input,31)==E_NOT_READY);
 input.bytes[0]=93; REQUIRE(lv_cell_deliver(c,&j,1,0,&input,31)==E_TYPE_MISMATCH);
 REQUIRE(lv_delivery_resolve(&route,31,RES_COMMITTED,89)==LV_OK);
 REQUIRE(lv_delivery_resolve(&route,31,RES_COMMITTED,89)==LV_OK);
 REQUIRE(lv_delivery_resolve(&route,31,RES_ROLLED_BACK,90)==E_TYPE_MISMATCH);
 count=0;REQUIRE(lv_delivery_pending(fs,pending,&count)==LV_OK && count==0);
 REQUIRE(lv_cell_stop(c,&j)==LV_OK && lv_cell_close(&c)==LV_OK);lv_arena_destroy(a);
}
int main(int argc,char **argv){
 REQUIRE(argc==2 && pipe(channel)==0);pid_t p=fork();REQUIRE(p>=0);
 if(!p){run(argv[1],0);abort();}
 int st;REQUIRE(waitpid(p,&st,0)==p && WIFEXITED(st) && WEXITSTATUS(st)==77);
 run(argv[1],1);close(channel[1]);unsigned char v;REQUIRE(read(channel[0],&v,1)==1 && v==92);REQUIRE(read(channel[0],&v,1)==0);close(channel[0]);
 puts("PASS: crash after external send; one byte observed, no replay, receipt conflict refused");
}
