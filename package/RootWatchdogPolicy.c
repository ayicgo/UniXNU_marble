// SPDX-License-Identifier: MIT
// Explicit RAM launch overrides for unavailable board services.
// Runs after writable scratch Data mounts, before the unchanged launchd exec.
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <stdarg.h>
#include <pexpert/pexpert.h>

static const char policy_head[] =
 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
 "<plist version=\"1.0\"><dict>";
static char policy[4096], jobs[200];
static const char cellular_jobs[] =
 "com.apple.CommCenterMobileHelper,com.apple.CommCenterRootHelper,"
 "com.apple.telephonyutilities.callservicesd,com.apple.voicemail.vmd,com.apple.CallHistorySyncHelper";
/* Verified unavailable hardware, diagnostic probes, crash-looping services, and
 * telemetry uploaders on marble. Set marble-keep-bg=1 to keep them enabled.
 * The stock thermal policy expects Apple SMC/HID thermal sensors absent on SM7475;
 * SM7475 hardware TSENS throttling stays active inside MarbleCpu and MarbleGmu. */
static const char board_bg_jobs[] =
 "org.unixnu.marble.haptics.probe,"
 "com.apple.thermalmonitord,"
 "com.apple.gamed,"
 "com.apple.analyticsd,com.apple.audioanalyticsd,com.apple.wifianalyticsd,"
 "com.apple.DumpPanic,com.apple.OTACrashCopier,com.apple.diagnosticspushd,"
 "com.apple.symptomsd-diag,com.apple.hangtelemetryd,"
 "com.apple.nfcd,com.apple.carkitd,"
 "com.apple.nanoprefsyncd.2,com.apple.nanotimekitcompaniond,com.apple.wcd,"
 "com.apple.nearbyd,com.apple.routined,"
 "com.apple.momentsd,com.apple.icloud.findmydeviced,"
 "com.apple.spotlightknowledged.updater,com.apple.tipsd";
volatile int sheng_watchdog_policy_status=-1;
extern uint32_t vm_compressor_mode __attribute__((weak_import));
extern boolean_t memorystatus_freeze_enabled __attribute__((weak_import));
extern int vm_num_swap_files __attribute__((weak_import));
extern uint32_t memorystatus_frozen_count __attribute__((weak_import));
extern uint64_t memorystatus_thaw_count_since_boot __attribute__((weak_import));
extern void vm_swap_retry_creation(void) __attribute__((weak_import));

static int ensure_swap_dir(proc_t p, uint64_t scratch) {
 const char *vm_dir="/private/var/vm";
 int32_t result=0;
 int err=copyout(vm_dir,scratch,strlen(vm_dir)+1);
 if(err)return err;
 struct mkdir_args md={.path=scratch,.mode=0755};
 err=mkdir(p,&md,&result);
 if(err==EEXIST)err=0;
 if(!err){
  struct chmod_args ch={.path=scratch,.mode=0755};
  (void)chmod(p,&ch,&result);
 }
 return err;
}


/* Ordered first-boot Data skeleton from the official opi5plus ensure_dirs.
 * Runs after the writable Data mount and before launchd/mobileactivationd.
 * Entries are created 0755 (tmp 01777) and repaired on EEXIST so a seed
 * produced on the host does not leave wrong ownership/modes behind. */
struct marble_data_dir { const char *path; mode_t mode; uid_t uid; gid_t gid; };

/* The kernel is built with CONFIG_NO_PRINTF_STRINGS: printf() is a no-op,
 * while vprintf() still formats into the msgbuf captured by RootStage
 * diagnostics (ROOTLOG1), so keep these checkpoints observable. */
static void marble_data_log(const char *fmt, ...) {
 va_list ap;
 va_start(ap,fmt);
 vprintf(fmt,ap);
 va_end(ap);
}
static const struct marble_data_dir marble_data_dirs[] = {
 {"/private/var/db",0755,0,0},
 {"/private/var/db/timezone",0755,0,0},
 {"/private/var/db/diagnostics",0755,0,0},
 {"/private/var/db/uuidtext",0755,0,0},
 {"/private/var/db/com.apple.xpc.launchd",0755,0,0},
 {"/private/var/mobile",0755,501,501},
 {"/private/var/mobile/tmp",0755,501,501},
 {"/private/var/mobile/Library",0755,501,501},
 {"/private/var/vm",0755,0,0},
 {"/private/var/tmp",01777,0,0},
 {"/private/var/keybags",0755,0,0},
 {"/private/var/preferences",0755,0,0},
 {"/private/var/root",0700,0,0},
 {"/private/var/run",0755,0,0},
 {"/private/var/log",0755,0,0},
 {"/private/var/protected",0755,0,0},
 {"/private/var/containers",0755,0,0},
 {"/private/var/containers/Shared",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/ucrt",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/dcrt",0755,0,0},
 {"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/internal",0755,0,0},
 {"/private/var/containers/Data",0755,0,0},
 {"/private/var/containers/Data/System",0755,0,0},
 {"/private/var/hardware",0755,0,0},
 {"/private/var/hardware/MobileActivation",0755,0,0},
 {"/private/var/hardware/dcrt",0755,0,0},
 {"/private/var/hardware/sdcrt",0755,0,0},
 {"/private/var/hardware/factory",0755,0,0},
 {"/private/var/mobile/Library/mad",0755,501,501},
 {"/private/var/mobile/Library/Preferences",0755,501,501},
};

static int marble_data_set_attrs(const char *path,const struct marble_data_dir *entry) {
 vfs_context_t ctx=vfs_context_kernel();
 vnode_t vp=NULLVP;
 int error=vnode_lookup(path,VNODE_LOOKUP_NOFOLLOW,&vp,ctx);
 if(error)return error;
 if(vnode_vtype(vp)!=VDIR){vnode_put(vp);return ENOTDIR;}
 struct vnode_attr va;
 VATTR_INIT(&va);
 VATTR_SET(&va,va_uid,entry->uid);
 VATTR_SET(&va,va_gid,entry->gid);
 VATTR_SET(&va,va_mode,entry->mode);
 error=vnode_setattr(vp,&va,ctx);
 vnode_put(vp);
 return error;
}

static void ensure_marble_data_skeleton(proc_t p,uint64_t scratch) {
 unsigned failed=0;
 const unsigned count=(unsigned)(sizeof(marble_data_dirs)/sizeof(marble_data_dirs[0]));
 for(unsigned i=0;i<count;i++) {
  const struct marble_data_dir *entry=&marble_data_dirs[i];
  int32_t result=0;
  struct mkdir_args md={.path=scratch,.mode=entry->mode};
  int error=copyout(entry->path,scratch,strlen(entry->path)+1);
  if(!error)error=mkdir(p,&md,&result);
  if(error==EEXIST)error=0;
  if(!error)error=marble_data_set_attrs(entry->path,entry);
  if(error) {
   failed++;
   marble_data_log("MarbleDataSkeleton: %s failed %d\n",entry->path,error);
  }
 }
 marble_data_log("MarbleDataSkeleton: dirs=%u failed=%u\n",count,failed);
}

static int append_job(const char **cursor) {
 const char *start=*cursor,*end=start;
 while(*end && *end!=',')end++;
 if(end>start) {
  size_t used=strlen(policy);
  int length=snprintf(policy+used,sizeof(policy)-used,"<key>%.*s</key><true/>",(int)(end-start),start);
  if(length<0 || (size_t)length>=sizeof(policy)-used)return EINVAL;
 }
 *cursor=*end?end+1:end;
 return 0;
}

int sheng_boot_watchdog_policy(void *process, uint64_t scratch) {
 proc_t p=process;
 int enabled=0,error=0,fd=-1;int32_t result=0;
 int vm_err=ensure_swap_dir(p,scratch);
 if(!vm_err && &vm_swap_retry_creation)vm_swap_retry_creation();
 uint32_t comp_mode=&vm_compressor_mode?vm_compressor_mode:0;
 int frz_en=&memorystatus_freeze_enabled?(int)memorystatus_freeze_enabled:-1;
 int sw_files=&vm_num_swap_files?vm_num_swap_files:-1;
 uint32_t frozen=&memorystatus_frozen_count?memorystatus_frozen_count:0;
 uint64_t thaw=&memorystatus_thaw_count_since_boot?memorystatus_thaw_count_since_boot:0;
 printf("marble-freezer: vm_dir=%d vm_comp=%u freeze=%d swap=%d frozen=%u thaw=%llu\n",
        vm_err,comp_mode,frz_en,sw_files,frozen,(unsigned long long)thaw);
 ensure_marble_data_skeleton(p,scratch);
 PE_parse_boot_argn("sheng-disable-watchdogd",&enabled,sizeof(enabled));
 if(!PE_parse_boot_argn("sheng-disable-jobs",jobs,sizeof(jobs)))jobs[0]=0;
 jobs[sizeof(jobs)-1]=0;
 if(enabled!=1 && !jobs[0])return 0;
 for(const char *c=jobs;*c;c++)
  if(!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||*c=='.'||*c=='-'||*c==','))return EINVAL;
 strlcpy(policy,policy_head,sizeof(policy));
 if(enabled==1)strlcat(policy,"<key>com.apple.watchdogd</key><true/>",sizeof(policy));
 for(const char *cursor=jobs;*cursor;)if((error=append_job(&cursor)))return error;
 {
  unsigned modem=0;
  PE_parse_boot_argn("marble-modem",&modem,sizeof(modem));
  if(modem!=1)
   for(const char *cursor=cellular_jobs;*cursor;)if((error=append_job(&cursor)))return error;
 }
 {
  unsigned keep_bg=0;
  PE_parse_boot_argn("marble-keep-bg",&keep_bg,sizeof(keep_bg));
  if(!keep_bg)
   for(const char *cursor=board_bg_jobs;*cursor;)if((error=append_job(&cursor)))return error;
 }
 if(strlcat(policy,"</dict></plist>\n",sizeof(policy))>=sizeof(policy))return EINVAL;
 const char *directory="/private/var/db/com.apple.xpc.launchd";
 const char *path="/private/var/db/com.apple.xpc.launchd/disabled.plist";
 if((error=copyout(directory,scratch,strlen(directory)+1)))goto done;
 struct mkdir_args md={.path=scratch,.mode=0755};
 error=mkdir(p,&md,&result);
 if(error && error!=EEXIST)goto done;
 if((error=copyout(path,scratch,strlen(path)+1)))goto done;
 // With persistent Data the previous boot's file is there: this policy is rewritten in place on every boot (it must follow the
 // boot arguments). Symlinks are still refused (O_NOFOLLOW) and the fstat check below insists on a root-owned regular file.
 struct open_args op={.path=scratch,.flags=O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,.mode=0644};
 if((error=open(p,&op,&result)))goto done;
 fd=result;
 // Copy through the scratch range below the cache-mount environment slots.
 for(size_t sent=0,total=strlen(policy);sent<total;) {
  size_t piece=total-sent<0x1f0?total-sent:0x1f0;
  if((error=copyout(policy+sent,scratch+0x200,piece)))goto done;
  struct write_args wr={.fd=fd,.cbuf=scratch+0x200,.nbyte=piece};
  user_ssize_t written=0;
  if((error=write(p,&wr,&written)))goto done;
  if(written!=(user_ssize_t)piece){error=EIO;goto done;}
  sent+=piece;
 }
 struct fchown_args owner={.fd=fd,.uid=0,.gid=0};
 if((error=fchown(p,&owner,&result)))goto done;
 struct fchmod_args mode={.fd=fd,.mode=0644};
 if((error=fchmod(p,&mode,&result)))goto done;
 struct fsync_args sync={.fd=fd};
 if((error=fsync(p,&sync,&result)))goto done;
 // Preserve the cache-mount environment slots at +0x400, +0x500, +0x600.
 struct fstat64_args sa={.fd=fd,.ub=scratch+0x800};struct stat64 st={0};
 if((error=sys_fstat64(p,&sa,&result)) || (error=copyin(sa.ub,&st,sizeof(st))))goto done;
 if(st.st_uid!=0 || st.st_gid!=0 || !S_ISREG(st.st_mode) || (st.st_mode&0777)!=0644 || st.st_size!=(off_t)(strlen(policy)))error=EINVAL;
 done:
 if(fd>=0){struct close_args cl={.fd=fd};int e=sys_close(p,&cl,&result);if(!error)error=e;}
 // A real empty migration marker selects the qualified modern override loader.
 if(!error) {
  const char *marker="/private/var/db/com.apple.xpc.launchd/disabled.migrated";
  error=copyout(marker,scratch,strlen(marker)+1);
  if(!error) {
   struct open_args mark={.path=scratch,.flags=O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,.mode=0644};
   error=open(p,&mark,&result);
   if(!error){struct close_args cl={.fd=result};error=sys_close(p,&cl,&result);}
   else if(error==EEXIST)error=0;
  }
 }
 sheng_watchdog_policy_status=error;
 printf("RootStage launch policy status=%d watchdog=%d jobs=%s\n",error,enabled==1,jobs);
 return error;
}
