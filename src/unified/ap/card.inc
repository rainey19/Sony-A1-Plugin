/* Same drive convention as FL23, distinct slots. Never remove the selected valid slot. */
static u8 ext_drive;
u32 a1_file_info,a1_wav_route;
/* Sound selection never changes the card used for settings. Read only
   the loader's local receipt. No paths or commands are taken from it. */
static u8 wav_loader_drive(void){
    static const char prefix[]="CARDLOAD_DRIVE ";
    enum { WAV_SYS_READ=63 };
    char buf[512];
    i64 fd=fl_sc6(FL_SYS_openat,FL_AT_FDCWD,(i64)"/tmp_wbshd/a1cardload.log",0,0,0,0);
    if(fd<0)return 0;
    i64 n=fl_sc6(WAV_SYS_READ,fd,(i64)buf,sizeof buf,0,0,0);
    if(fl_sc6(FL_SYS_close,fd,0,0,0,0,0) || n<=0 || n>=(i64)sizeof buf)return 0;
    u8 found=0;
    for(u32 i=0;i+sizeof(prefix)+1<(u32)n;i++){
        if(i && buf[i-1]!='\n')continue;
        u32 j=0;
        while(j<sizeof(prefix)-1 && buf[i+j]==prefix[j])j++;
        if(j!=sizeof(prefix)-1)continue;
        u8 d=(u8)buf[i+j];
        if((d=='A'||d=='B') && buf[i+j+1]==':' && (buf[i+j+2]=='\r'||buf[i+j+2]=='\n'))found=d;
    }
    return found;
}
int a1_card_input(const char *name,void *out,u32 limit){
    fl_fsys_drives_fn fm=(fl_fsys_drives_fn)dlsym(RTLD_DEFAULT,"Fsys_GetMountDrives");
    fl_fsys_open_fn fo=(fl_fsys_open_fn)dlsym(RTLD_DEFAULT,"Fsys_Open");
    fl_fsys_read_fn fr=(fl_fsys_read_fn)dlsym(RTLD_DEFAULT,"Fsys_Read");
    fl_fsys_close_fn fc=(fl_fsys_close_fn)dlsym(RTLD_DEFAULT,"Fsys_Close");
    a1_wav_route=0;
    if(!fm||!fo||!fr||!fc){a1_file_info=2;return -1;}
    u32 mask=fm()&3u;
    if(!mask){a1_file_info=1;return -1;}
    u8 loader=mask==3?wav_loader_drive():0;
    u8 first=mask==1?'A':mask==2?'B':loader?loader:'B';
    a1_wav_route=(mask<<24)|((u32)loader<<16)|((u32)first<<8);
    for(u32 i=0;i<2;i++){
        u8 d=i?(first=='A'?'B':'A'):first;
        a1_file_info=(u32)d<<8;
        if((fm()&3u)!=mask){a1_file_info|=6;return -1;}
        char path[32];void *h=0;
        fl_build_slot_path(path,d,name);
        a1_wav_route|=1u<<(d-'A');
        if(fo(path,&h,FL_FSYS_READ_FLAG)||!h){
            if(!i && mask==3)continue;
            a1_file_info|=3;return -1;
        }
        i32 n=fr(h,out,limit);
        if(fc(h)){a1_file_info|=4;return -1;}
        if(n<0){a1_file_info|=5;return -1;}
        if((fm()&3u)!=mask){a1_file_info|=6;return -1;}
        if((u32)n>=limit){a1_file_info|=7;return -2;}
        return (int)n;
    }
    return -1;
}
static u32 ext_seen;
static const char *ext_file(u32 i){static const char *const names[]={"A1EX6A.CFG","A1EX6B.CFG","A1EXTA.CFG","A1EXTB.CFG","A1EX2A.CFG","A1EX2B.CFG","A1EX3A.CFG","A1EX3B.CFG","A1EX4A.CFG","A1EX4B.CFG","A1EX5A.CFG","A1EX5B.CFG"};return names[i];}
/* Only a confirmed sound command may read its own file before leaving
   the menu. Keep the settings and FL paths restricted to live view. */
int a1_sound_card_ready(int live){
    if(!g_appfw_base || g_test_mode || g_fl_suspended || g_wake_pending || uprecap_is_busy() ||
       (fl_compute_flags()&(FL_SLEEP|FL_BURST|FL_RECORDING|FL_PRECAP)) ||
       g_fl_ui.opened || __atomic_load_n(&routing,__ATOMIC_ACQUIRE))return 0;
    if(live && !fl_is_standby_scene(fn_scene()))return 0;
    fl_fsys_drives_fn fm=(fl_fsys_drives_fn)dlsym(RTLD_DEFAULT,"Fsys_GetMountDrives");
    return fm && (fm()&3u);
}
/* The mounted card, or 0 while the card must be left alone. */
static u8 ext_idle_drive(void){
    if(!g_appfw_base || g_test_mode || g_fl_suspended || g_wake_pending || uprecap_is_busy() ||
       !fl_is_standby_scene(fn_scene()) || (fl_compute_flags()&(FL_SLEEP|FL_BURST|FL_RECORDING|FL_PRECAP)) ||
       g_fl_ui.opened || __atomic_load_n(&routing,__ATOMIC_ACQUIRE))return 0;
    return fl_pick_card_drive();
}
int ext_available(void){
    u8 drive=ext_idle_drive();
    if(!ext_drive)ext_drive=drive;
    return drive && drive==ext_drive;
}
__attribute__((noinline)) int ext_read(u32 i,void *buf,u32 len){
    fl_fsys_open_fn fo=(fl_fsys_open_fn)dlsym(RTLD_DEFAULT,"Fsys_Open");
    fl_fsys_read_fn fr=(fl_fsys_read_fn)dlsym(RTLD_DEFAULT,"Fsys_Read");
    fl_fsys_close_fn fc=(fl_fsys_close_fn)dlsym(RTLD_DEFAULT,"Fsys_Close");
    if(!fo||!fr||!fc||i>11||!ext_drive||fl_pick_card_drive()!=ext_drive)return -1;
    char path[32];void *h=0;
    fl_build_slot_path(path,ext_drive,ext_file(i));
    ext_seen&=~(1u<<i);
    if(fo(path,&h,FL_FSYS_READ_FLAG)||!h)return 0;
    ext_seen|=1u<<i;
    u8 raw[73];
    i32 got=fr(h,raw,sizeof raw);
    if(fc(h)||got<0||len!=(i<2?72:i>=8?68:i>=6?64:52))return -1;
    if((u32)got!=len)return 0;
    memcpy(buf,raw,len);
    return 1;
}
__attribute__((noinline)) int ext_replace(u32 i,const void *buf,u32 len){
    fl_fsys_open_fn fo=(fl_fsys_open_fn)dlsym(RTLD_DEFAULT,"Fsys_Open");
    fl_fsys_write_fn fw=(fl_fsys_write_fn)dlsym(RTLD_DEFAULT,"Fsys_Write");
    fl_fsys_close_fn fc=(fl_fsys_close_fn)dlsym(RTLD_DEFAULT,"Fsys_Close");
    fl_fsys_flush_fn ff=(fl_fsys_flush_fn)dlsym(RTLD_DEFAULT,"Fsys_Flush");
    fl_fsys_rename_fn rn=(fl_fsys_rename_fn)dlsym(RTLD_DEFAULT,"Fsys_Rename");
    fl_fsys_remove_fn rm=(fl_fsys_remove_fn)dlsym(RTLD_DEFAULT,"Fsys_Remove");
    if(!fo||!fw||!fc||!ff||!rn||!rm||i>1||len!=72||!ext_available())return 0;
    char tmp[32],dst[32];void *h=0;
    fl_build_slot_path(tmp,ext_drive,"A1EX6.TMP");
    fl_build_slot_path(dst,ext_drive,ext_file(i));
    if(fo(tmp,&h,FL_FSYS_WRITE_TRUNC_FLAG)||!h)return 0;
    i32 n=fw(h,buf,len),flush=ff(h),close=fc(h);
    if(n!=72||flush||close||!ext_available()){(void)rm(tmp);return 0;}
    if((ext_seen&(1u<<i)) && rm(dst)){(void)rm(tmp);return 0;}
    if(rn(tmp,ext_file(i))){(void)rm(tmp);return 0;}
    return 1;
}
/* Replace the lens and converter report. Text only, never read back, so unlike the settings it may go to
   a card that was mounted later. -1 when no card can be used now, 0 failed, 1 saved. */
int ext_report(const void *buf,u32 len){
    fl_fsys_open_fn fo=(fl_fsys_open_fn)dlsym(RTLD_DEFAULT,"Fsys_Open");
    fl_fsys_write_fn fw=(fl_fsys_write_fn)dlsym(RTLD_DEFAULT,"Fsys_Write");
    fl_fsys_close_fn fc=(fl_fsys_close_fn)dlsym(RTLD_DEFAULT,"Fsys_Close");
    fl_fsys_flush_fn ff=(fl_fsys_flush_fn)dlsym(RTLD_DEFAULT,"Fsys_Flush");
    if(!fo||!fw||!fc||!ff||!len)return 0;
    u8 drive=ext_idle_drive();
    if(!drive)return -1;
    char path[32];void *h=0;
    fl_build_slot_path(path,drive,"A1LENSTC.TXT");
    if(fo(path,&h,FL_FSYS_WRITE_TRUNC_FLAG)||!h)return 0;
    i32 n=fw(h,buf,len),flush=ff(h),close=fc(h);
    return n==(i32)len&&!flush&&!close;
}
#ifdef LENS_LIVE_LOG
/* Diagnostic builds: write to every mounted card, whichever one holds the settings.
   Returns 0 when at least one card took the file, otherwise why not: low bits are the conditions of
   ext_available(), 0x100 << drive a failed open, 0x400 << drive a failed write. */
u32 ext_live_write(const char *name,const void *buf,u32 len,u32 *drives){
    fl_fsys_drives_fn fm=(fl_fsys_drives_fn)dlsym(RTLD_DEFAULT,"Fsys_GetMountDrives");
    fl_fsys_open_fn fo=(fl_fsys_open_fn)dlsym(RTLD_DEFAULT,"Fsys_Open");
    fl_fsys_write_fn fw=(fl_fsys_write_fn)dlsym(RTLD_DEFAULT,"Fsys_Write");
    fl_fsys_close_fn fc=(fl_fsys_close_fn)dlsym(RTLD_DEFAULT,"Fsys_Close");
    fl_fsys_flush_fn ff=(fl_fsys_flush_fn)dlsym(RTLD_DEFAULT,"Fsys_Flush");
    u32 mask=fm?fm()&3u:0,why=0;
    *drives=mask|((u32)ext_drive<<8)|((u32)g_fl_card_drv<<16);
    if(!g_appfw_base || g_test_mode)why|=1u;
    if(g_fl_suspended || g_wake_pending)why|=2u;
    if(uprecap_is_busy())why|=4u;
    if(!fl_is_standby_scene(fn_scene()))why|=8u;
    if(fl_compute_flags()&(FL_SLEEP|FL_BURST|FL_RECORDING|FL_PRECAP))why|=16u;
    if(g_fl_ui.opened || __atomic_load_n(&routing,__ATOMIC_ACQUIRE))why|=32u;
    if(!fo||!fw||!fc||!ff)why|=64u;
    if(!mask)why|=128u;
    if(why)return why;
    u32 good=0;
    for(u32 i=0;i<2;i++){
        if(!(mask&(1u<<i)))continue;
        char path[32];void *h=0;
        fl_build_slot_path(path,(u8)('A'+i),name);
        if(fo(path,&h,FL_FSYS_WRITE_TRUNC_FLAG)||!h){why|=0x100u<<i;continue;}
        i32 n=fw(h,buf,len),flush=ff(h),close=fc(h);
        if(n==(i32)len&&!flush&&!close)good=1;else why|=0x400u<<i;
    }
    return good?0:why;
}
#endif
