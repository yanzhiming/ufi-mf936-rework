/* Small authenticated control service for the MF936.  No dependencies beyond libc.
 * The bearer token is provisioned out of band in a root-readable file; it is never served.
 */
#define _POSIX_C_SOURCE 200809L
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include "at_sms.h"

#define MAXREQ 50000
#define MAXBODY 48000
#define MAXSD (1024UL * 1024UL * 1024UL)
/* 有界请求处理（#14）：头部/正文读取与响应发送都有总预算，
 * 单个慢连接不再能长期阻塞整个串行服务。 */
#define HDR_BUDGET_MS  10000
#define BODY_BUDGET_MS 10000
#define SEND_BUDGET_MS 60000
static const char *origin;
static char runtime_origin[160];
static char token[65];
static const char *base = "/mnt/userdata/proxy";
static long g_send_deadline;
static unsigned long g_outbox_seq;
static long mstime(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (long)t.tv_sec*1000+t.tv_nsec/1000000;}
static int allsend(int fd,const char *p,size_t n) { while(n){if(g_send_deadline&&mstime()>g_send_deadline)return -1;ssize_t k=send(fd,p,n,0); if(k<0&&errno==EINTR)continue; if(k<=0)return -1;p+=k;n-=k;}return 0; }
/* poll 等待剩余预算后 recv；返回 k>0 数据，0=预算耗尽/超时，-1=错误或对端关闭 */
static int recv_bounded(int fd,char *buf,size_t cap,long deadline){long left=deadline-mstime();if(left<=0)return 0;struct pollfd p={fd,POLLIN,0};int pr=poll(&p,1,(int)left);if(pr<=0)return 0;ssize_t k=recv(fd,buf,cap,0);return k>0?(int)k:-1;}
static void reply(int fd,int code,const char *reason,const char *cors,const char *body){char h[1024];int n=snprintf(h,sizeof h,"HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n%s%s%sContent-Length: %zu\r\n\r\n",code,reason,cors?"Access-Control-Allow-Origin: ":"",cors?cors:"",cors?"\r\nVary: Origin\r\n":"",strlen(body)); if(n>0&&(size_t)n<sizeof h){allsend(fd,h,(size_t)n);allsend(fd,body,strlen(body));}}
static void preflight(int fd,const char *cors){char h[512];int n=snprintf(h,sizeof h,"HTTP/1.1 204 No Content\r\nAccess-Control-Allow-Origin: %s\r\nVary: Origin\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Headers: Authorization, Content-Type, X-Device-AD\r\nAccess-Control-Max-Age: 600\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",cors);if(n>0&&(size_t)n<sizeof h)allsend(fd,h,(size_t)n);}
static int equal_token(const char *s){unsigned diff=0;size_t i;if(strlen(s)!=64)return 0;for(i=0;i<64;i++)diff|=(unsigned char)s[i]^(unsigned char)token[i];return diff==0;}
static char authority[128];
static int sms_only;
static unsigned short upstream_port = 80;
static int request_host_allowed(const char *host){return !strcmp(host,authority);}
static const char *origin_match(const char *candidate){return !strcmp(candidate,origin)?origin:0;}
static int make_listener(const char *addr,unsigned long port){struct sockaddr_in a;int ls,on=1;ls=socket(AF_INET,SOCK_STREAM,0);if(ls<0)return -1;if(fcntl(ls,F_SETFD,FD_CLOEXEC)<0){close(ls);return -1;}setsockopt(ls,SOL_SOCKET,SO_REUSEADDR,&on,sizeof on);memset(&a,0,sizeof a);a.sin_family=AF_INET;a.sin_port=htons((unsigned short)port);if(inet_pton(AF_INET,addr,&a.sin_addr)!=1||bind(ls,(struct sockaddr*)&a,sizeof a)<0||listen(ls,8)<0){close(ls);return -1;}return ls;}
static int url_decode(const char *s,size_t len,char *out,size_t cap){size_t n=0;for(size_t i=0;i<len;i++){unsigned char c=(unsigned char)s[i];if(c=='+')c=' ';else if(c=='%'){int x,y;if(i+2>=len)return -1;x=isdigit((unsigned char)s[i+1])?s[i+1]-'0':tolower((unsigned char)s[i+1])-'a'+10;y=isdigit((unsigned char)s[i+2])?s[i+2]-'0':tolower((unsigned char)s[i+2])-'a'+10;if(x<0||x>15||y<0||y>15)return -1;c=(unsigned char)(x*16+y);i+=2;}if(!c||c<32||c==127||n+1>=cap)return -1;out[n++]=(char)c;}out[n]=0;return 0;}
/* ---- 平面对象 JSON 的字符串字段提取（#6）----
 * 之前用字符串截取，前端发来的 \\n、\\" 等转义被原样送进短信正文。
 * 现在做完整反转义：\" \\ \/ \b \f \n \r \t \uXXXX（含代理对→UTF-8）。
 * 返回 0=提取成功，1=字段不存在，-1=JSON 非法或值超长。 */
static int json_hex4(const char *p,unsigned *cp){unsigned v=0;for(int i=0;i<4;i++){char c=p[i];v<<=4;if(c>='0'&&c<='9')v|=(unsigned)(c-'0');else if(c>='a'&&c<='f')v|=(unsigned)(c-'a'+10);else if(c>='A'&&c<='F')v|=(unsigned)(c-'A'+10);else return -1;}*cp=v;return 0;}
static int json_utf8_put(char *out,size_t cap,size_t *n,unsigned cp){if(cp<0x80){if(*n+1>=cap)return -1;out[(*n)++]=(char)cp;}else if(cp<0x800){if(*n+2>=cap)return -1;out[(*n)++]=(char)(0xC0|(cp>>6));out[(*n)++]=(char)(0x80|(cp&0x3F));}else if(cp<0x10000){if(*n+3>=cap)return -1;out[(*n)++]=(char)(0xE0|(cp>>12));out[(*n)++]=(char)(0x80|((cp>>6)&0x3F));out[(*n)++]=(char)(0x80|(cp&0x3F));}else{if(*n+4>=cap)return -1;out[(*n)++]=(char)(0xF0|(cp>>18));out[(*n)++]=(char)(0x80|((cp>>12)&0x3F));out[(*n)++]=(char)(0x80|((cp>>6)&0x3F));out[(*n)++]=(char)(0x80|(cp&0x3F));}return 0;}
static int json_field(const char *body,const char *name,char *out,size_t cap){char key[64];int klen=snprintf(key,sizeof key,"\"%s\"",name);if(klen<=0||(size_t)klen>=sizeof key)return -1;const char *p=body;while((p=strstr(p,key))){const char *q=p+klen;while(*q==' '||*q=='\t')q++;if(*q!=':'){p+=klen;continue;}q++;while(*q==' '||*q=='\t')q++;if(*q!='"'){const char *st=q;if(*st=='-')st++;if(!isdigit((unsigned char)*st))return -1;while(isdigit((unsigned char)*st))st++;if(*st=='.'||*st=='e'||*st=='E')return -1;size_t nl=(size_t)(st-q);if(nl>cap-1)return -1;memcpy(out,q,nl);out[nl]=0;return 0;}q++;size_t n=0;while(*q&&*q!='"'){unsigned char c=(unsigned char)*q;if(c<0x20)return -1;if(c!='\\'){if(n+1>=cap)return -1;out[n++]=(char)c;q++;continue;}q++;char e=*q++;unsigned cp;switch(e){case '"':case '\\':case '/':cp=(unsigned char)e;break;case 'b':cp='\b';break;case 'f':cp='\f';break;case 'n':cp='\n';break;case 'r':cp='\r';break;case 't':cp='\t';break;case 'u':{if(json_hex4(q,&cp))return -1;q+=4;if(cp>=0xD800&&cp<=0xDBFF&&q[0]=='\\'&&q[1]=='u'){unsigned lo;if(json_hex4(q+2,&lo))return -1;if(lo>=0xDC00&&lo<=0xDFFF){cp=0x10000+((cp-0xD800)<<10)+(lo-0xDC00);q+=6;}else cp=0xFFFD;}else if(cp>=0xD800&&cp<=0xDFFF)cp=0xFFFD;break;}default:return -1;}if(json_utf8_put(out,cap,&n,cp))return -1;}if(*q!='"')return -1;out[n]=0;return 0;}return 1;}
static int outbox_dir(char *p,size_t cap){const char *v=getenv("SS_API_SMS_OUTBOX_DIR");if(v&&*v)return snprintf(p,cap,"%s",v)>=(int)cap?-1:0;return snprintf(p,cap,"%s/agent/local-outbox",base)>=(int)cap?-1:0;}
static int outbox_escape(const char *s,char *o,size_t cap){size_t n=0;if(cap<3)return -1;o[n++]='"';for(;*s;s++){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\'){if(n+2>=cap)return -1;o[n++]='\\';o[n++]=(char)c;}else if(c<32){if(n+6>=cap)return -1;int k=snprintf(o+n,cap-n,"\\u%04x",c);if(k!=6)return -1;n+=6;}else{if(n+1>=cap)return -1;o[n++]=(char)c;}}if(n+2>cap)return -1;o[n++]='"';o[n]=0;return 0;}
#define SMS_OUTBOX_LIMIT 200
static int cloud_mode_enabled(void){char p[512],line[256];snprintf(p,sizeof p,"%s/agent/mf936-agent.conf",base);FILE *f=fopen(p,"r");if(!f)return 0;int enabled=0;while(fgets(line,sizeof line,f))if(!strncmp(line,"cloud_enabled",13)){char *e=strchr(line,'=');if(e){e++;while(*e==' '||*e=='\t')e++;enabled=*e=='1';}break;}fclose(f);return enabled;}
static int outbox_make_room(void){
 char dir[512]; if(outbox_dir(dir,sizeof dir)||(mkdir(dir,0700)&&errno!=EEXIST))return -1;
 for(;;){DIR *d=opendir(dir);if(!d)return -1;int count=0,cloud=cloud_mode_enabled();char oldest[256]="",oldest_done[256]="";struct dirent *e;
  while((e=readdir(d))){size_t n=strlen(e->d_name);int isdone=n>5&&!strcmp(e->d_name+n-5,".done"),ispending=n>5&&!strcmp(e->d_name+n-5,".json");if(!isdone&&!ispending)continue;count++;if(!oldest[0]||strcmp(e->d_name,oldest)<0)snprintf(oldest,sizeof oldest,"%s",e->d_name);if(isdone&&(!oldest_done[0]||strcmp(e->d_name,oldest_done)<0))snprintf(oldest_done,sizeof oldest_done,"%s",e->d_name);
  }closedir(d);if(count<SMS_OUTBOX_LIMIT)return 0;const char *victim=cloud?oldest_done:oldest;if(!victim[0])return -1;char path[800];if(snprintf(path,sizeof path,"%s/%s",dir,victim)>=(int)sizeof path||unlink(path))return -1;
 }
}
static int outbox_store(const char *number,const char *text,long long ts,char *id,size_t idcap){char dir[512],path[640],tmp[660],jn[128],jt[8192],doc[8500];if(outbox_dir(dir,sizeof dir)||outbox_make_room()||outbox_escape(number,jn,sizeof jn)||outbox_escape(text,jt,sizeof jt))return -1;snprintf(id,idcap,"%lld-%lu",ts,++g_outbox_seq);if(snprintf(doc,sizeof doc,"{\"id\":\"%s\",\"number\":%s,\"text\":%s,\"timestamp\":%lld,\"simSlot\":0}",id,jn,jt,ts)>=(int)sizeof doc)return -1;if(snprintf(path,sizeof path,"%s/%s.json",dir,id)>=(int)sizeof path||snprintf(tmp,sizeof tmp,"%s.tmp",path)>=(int)sizeof tmp)return -1;int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return -1;size_t n=strlen(doc);ssize_t w=write(fd,doc,n);int rc=(w==(ssize_t)n&&fsync(fd)==0&&close(fd)==0&&rename(tmp,path)==0)?0:-1;if(rc){close(fd);unlink(tmp);}return rc;}
static void sms_outbox_endpoint(int fd,const char *method,const char *path,const char *body,const char *cors){char dir[512],out[28000],*p=out;size_t left=sizeof out;int pending_only=strstr(path,"pending=1")!=NULL;if(outbox_dir(dir,sizeof dir)){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}if(!strcmp(method,"POST")){char id[64],file[640];if(json_field(body,"id",id,sizeof id)||!id[0]||strspn(id,"0123456789-")!=strlen(id)||snprintf(file,sizeof file,"%s/%s.json",dir,id)>=(int)sizeof file){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid id\"}");return;}char done[650];snprintf(done,sizeof done,"%s/%s.done",dir,id);if(rename(file,done)&&errno!=ENOENT){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}reply(fd,200,"OK",cors,"{\"ok\":true}");return;}if(strcmp(method,"GET")){reply(fd,405,"Method Not Allowed",cors,"{\"ok\":false}");return;}DIR *d=opendir(dir);p+=snprintf(p,left,"{\"ok\":true,\"messages\":[");left=sizeof out-(size_t)(p-out);int first=1,count=0;if(d){struct dirent *e;while((e=readdir(d))&&count<100){size_t l=strlen(e->d_name);int done=l>5&&!strcmp(e->d_name+l-5,".done"),json=l>5&&!strcmp(e->d_name+l-5,".json");if((!done&&!json)||(pending_only&&!json))continue;char file[640],buf[10000];if(snprintf(file,sizeof file,"%s/%s",dir,e->d_name)>=(int)sizeof file)continue;int f=open(file,O_RDONLY|O_NOFOLLOW);if(f<0)continue;struct stat st;if(fstat(f,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>9000){close(f);continue;}ssize_t n=read(f,buf,sizeof buf-1);close(f);if(n<=0)continue;buf[n]=0;char *id=strstr(buf,"\"id\":\"");char *num=strstr(buf,"\"number\":");char *txt=strstr(buf,"\"text\":");char *ts=strstr(buf,"\"timestamp\":");if(!id||!num||!txt||!ts)continue;id+=6;char *ie=strchr(id,'"');if(!ie)continue;*ie=0;num+=9;txt+=7;ts+=12;char *te=strchr(ts,',');if(!te)te=strchr(ts,'}');if(!te)continue;*te=0;int k=snprintf(p,left,"%s{\"id\":\"%s\",\"number\":%s,\"text\":%s,\"timestamp\":%s,\"uploaded\":%s}",first?"":",",id,num,txt,ts,done?"true":"false");if(k<0||(size_t)k>=left)break;p+=k;left-=(size_t)k;first=0;count++;}closedir(d);}snprintf(p,left,"]}");reply(fd,200,"OK",cors,out);}
static int form_value(const char *form,const char *want,char *out,size_t cap){int found=0;while(*form){const char *end=strchr(form,'&'),*eq;char key[128];size_t len=end?(size_t)(end-form):strlen(form);eq=memchr(form,'=',len);if(!eq)return -1;if(url_decode(form,(size_t)(eq-form),key,sizeof key))return -1;if(!strcmp(key,want)){if(found++||url_decode(eq+1,len-(size_t)(eq-form)-1,out,cap))return -1;}if(!end)break;form=end+1;}return found==1?0:-1;}
static int allowed_login_form(const char *form){unsigned seen=0;char id[32]="",pass[128]="",istest[16]="";while(*form){const char *end=strchr(form,'&'),*eq;char key[64],value[256];size_t len=end?(size_t)(end-form):strlen(form);unsigned bit;eq=memchr(form,'=',len);if(!eq||url_decode(form,(size_t)(eq-form),key,sizeof key)||url_decode(eq+1,len-(size_t)(eq-form)-1,value,sizeof value))return 0;if(!strcmp(key,"goformId"))bit=1;else if(!strcmp(key,"password"))bit=2;else if(!strcmp(key,"isTest"))bit=4;else if(!strcmp(key,"AD"))bit=8;else return 0;if(seen&bit)return 0;seen|=bit;if(bit==1){if(strlen(value)>=sizeof id)return 0;strcpy(id,value);}else if(bit==2){if(strlen(value)>=sizeof pass)return 0;strcpy(pass,value);}else if(bit==4){if(strlen(value)>=sizeof istest)return 0;strcpy(istest,value);}if(!end)break;form=end+1;}if((seen&4)&&strcmp(istest,"false"))return 0;if(!strcmp(id,"LOGOUT"))return !(seen&2);if(strcmp(id,"LOGIN")||!(seen&2)||strlen(pass)!=64)return 0;for(const char *p=pass;*p;p++)if(!isxdigit((unsigned char)*p))return 0;return 1;}
/* Read families: fixed prefix whose remainder is purely numeric. */
static int allowed_family(const char *p){static const struct{const char*pre;size_t n;}f[]={{"APN_config",sizeof"APN_config"-1},{"ipv6_APN_config",sizeof"ipv6_APN_config"-1},{"PortForwardRules_",sizeof"PortForwardRules_"-1},{"IPPortFilterRules_",sizeof"IPPortFilterRules_"-1},{"IPPortFilterRulesv6_",sizeof"IPPortFilterRulesv6_"-1},{"PortMapRules_",sizeof"PortMapRules_"-1}};size_t i;for(i=0;i<sizeof f/sizeof*f;i++)if(!strncmp(p,f[i].pre,f[i].n)){const char*d=p+f[i].n;if(!*d)return 0;while(*d){if(!isdigit((unsigned char)*d))return 0;d++;}return 1;}return 0;}
/* Pass-through reads. APN slots can contain credentials and device identifiers
 * are sensitive; the legacy endpoint does not itself authenticate reads. */
static int allowed_query(const char *q){char cmds[2048],*p,*save;static const char *allow="|LD|loginfo|psw_fail_num_str|login_lock_time|Language|cr_version|RD"
 /* home / status bar */
 "|signalbar|network_type|network_provider|ppp_status|wan_ipaddr|simcard_roam|sta_ip_status|spn_display_flag|spn_name_data|battery_value|battery_vol_percent|battery_pers|battery_capacity|battery_charging|rssi|rscp|lte_rsrp|wan_lte_ca"
 /* wifi basic and guest */
 "|EX_SSID1|SSID1|wifi_cur_state|wifi_enable|check_web_conflict|dial_mode|ppp_dial_conn_fail_counter|wifiEnabled|HideSSID|AuthMode|EncrypType|NoForwarding|MAX_Access_num|wifi_attr_max_station_number|qrcode_display_switch|m_ssid_enable|m_SSID|m_HideSSID|m_AuthMode|m_EncrypType|m_NoForwarding|m_MAX_Access_num|m_qrcode_display_switch|WPAPSK1_encode|m_WPAPSK1_encode"
 /* wifi advance / wps / mac filter / power */
 "|WirelessMode|CountryCode|Channel|HT_MCS|wifi_dfs_status|wifi_band|wifi_11n_cap|wifi_wps_index|WscModeOption|wps_mode|ACL_mode|wifi_mac_black_list|wifi_hostname_black_list|user_ip_addr|sysIdleTimeToSleep|auto_power_save|wifi_coverage"
 /* traffic and limits */
 "|realtime_tx_bytes|realtime_rx_bytes|realtime_time|realtime_tx_thrpt|realtime_rx_thrpt|monthly_tx_bytes|monthly_rx_bytes|monthly_time|date_month|data_volume_limit_switch|data_volume_limit_size|data_volume_alert_percent|data_volume_limit_unit|systime_mode"
 /* cellular and apn */
 "|ConnectionMode|roam_setting_option|current_network_mode|net_select|net_select_mode|m_netselect_save|m_netselect_contents|m_netselect_status|m_netselect_result|current_network|apn_interface_version|apn_mode|apn_index|ipv6_apn_index|wan_apn|pdp_type|pdp_type_ui|apn_select|pdp_select|pdp_addr|index|Current_index|apn_auto_config|ipv6_apn_auto_config|apn_num_preset|wan_dial|ppp_auth_mode|ppp_username|dns_mode|prefer_dns_manual|standby_dns_manual|ipv6_wan_apn|ipv6_pdp_type|ipv6_ppp_auth_mode|ipv6_ppp_username|ipv6_dns_mode|ipv6_prefer_dns_manual|ipv6_standby_dns_manual"
 /* devices */
 "|station_list|hostNameList|sta_count|m_sta_count"
 /* lan and firewall */
 "|lan_ipaddr|lan_netmask|mac_address|dhcpEnabled|dhcpStart|dhcpEnd|dhcpLease_hour|mtu|tcp_mss|PortForwardEnable|IPPortFilterEnable|DefaultFirewallPolicy|PortMapEnable|DMZEnable|DMZIPAddress|upnpEnabled|RemoteManagement|WANPingFilter"
 /* sim / pin / device info */
 "|pin_status|pinnumber|puknumber|sim_iccid|sim_imsi|msisdn|imei|model_name|hardware_version|web_version|wa_inner_version|cr_version|simcard_active_slot_temp|simcard_active_slot|usim_active|LocalDomain|modem_main_state|syslog_mode|debug_level|ipv6_wan_ipaddr|opms_wan_mode"
 /* ota / restore */
 "|new_version_state|current_upgrade_state|update_info|upgrade_result|dm_last_check_time|dm_update_successful_time|pack_size_info|restore_flag|GetUpgAutoSetting|upg_roam_switch|privacy_read_flag|if_has_select|dm_update_package_file_exist|is_mandatory"
 "|mgmt_quicken_power_on|need_hard_reboot|unlock_nck_time|web_wake_switch|web_sleep_switch|web_wake_time|web_sleep_time"
 "|sms_data_total|sms_cmd_status_info|sms_status_rpt_data|sms_received_flag|sts_received_flag|sms_unread_num|sms_db_change|ussd_write_flag|ussd_data_info|pbm_data_total|pbm_data_info|pbm_init_flag|pbm_capacity_info|pbm_write_flag|stk_write_flag|stk_menu|stk"
 "|sdcard_mode_option|sd_card_state|HTTP_SHARE_STATUS|HTTP_SHARE_CARD_USER|HTTP_SHARE_WR_AUTH|HTTP_SHARE_FILE|dlna_language|dlna_name|dlna_share_audio|dlna_share_video|dlna_share_image|dlna_scan_state|dlna_rescan_end|wifi_sta_connection|ap_station_mode|scan_finish|EX_APLIST|EX_APLIST1|wifi_profile|wifi_profile1|wifi_profile2|wifi_profile3|wifi_profile4|wifi_profile5|wifi_profile_num|";if(form_value(q,"cmd",cmds,sizeof cmds))return 0;p=strtok_r(cmds,",",&save);if(!p)return 0;do{char needle[160];if(snprintf(needle,sizeof needle,"|%s|",p)>=(int)sizeof needle||(!strstr(allow,needle)&&!allowed_family(p)))return 0;}while((p=strtok_r(0,",",&save)));return 1;}
/* Only the challenge and login status are available before control-token authentication. */
static int public_query(const char *q){char cmds[2048],*p,*save;const char *allow="|LD|loginfo|psw_fail_num_str|login_lock_time|Language|";if(form_value(q,"cmd",cmds,sizeof cmds))return 0;p=strtok_r(cmds,",",&save);if(!p)return 0;do{char needle[160];if(snprintf(needle,sizeof needle,"|%s|",p)>=(int)sizeof needle||!strstr(allow,needle))return 0;}while((p=strtok_r(0,",",&save)));return 1;}
static int sms_only_cmd(const char *q,const char *auth){char cmds[128];if(form_value(q,"cmd",cmds,sizeof cmds))return 0;if(!strcmp(cmds,"LD")||!strcmp(cmds,"loginfo")||!strcmp(cmds,"psw_fail_num_str,login_lock_time"))return 1;if(!strcmp(cmds,"wa_inner_version,cr_version")||!strcmp(cmds,"RD"))return !strncmp(auth,"Bearer ",7)&&equal_token(auth+7);return 0;}
static int sms_only_route(const char *method,const char *path,const char *auth,const char *body){
 if(!strcmp(method,"GET")&&(!strcmp(path,"/")||!strcmp(path,"/index.html")))return 1;
 if(!strcmp(method,"GET")&&!strcmp(path,"/favicon.ico"))return 1;
 if(!strcmp(method,"GET")&&!strncmp(path,"/assets/",8)&&!strstr(path,".."))return 1;
 if(!strcmp(method,"GET")&&!strncmp(path,"/goform/goform_get_cmd_process?",31))return sms_only_cmd(path+31,auth);
 if(!strcmp(method,"POST")&&!strcmp(path,"/goform/goform_set_cmd_process")){char id[32];if(allowed_login_form(body)&&!form_value(body,"goformId",id,sizeof id)){if(!strcmp(id,"LOGIN"))return 1;if(!strcmp(id,"LOGOUT"))return !strncmp(auth,"Bearer ",7)&&equal_token(auth+7);}return 0;}
 if(!strcmp(method,"GET")&&!strcmp(path,"/api/auth-check"))return 1;
 if(!strcmp(method,"GET")&&(!strncmp(path,"/api/sms/list",13)||!strcmp(path,"/api/sms/unread")||!strcmp(path,"/api/sms/outbox")||!strcmp(path,"/api/cloud-binding")||!strcmp(path,"/api/cloud-messages")||!strcmp(path,"/api/cloud-deletes")))return 1;
 if(!strcmp(method,"POST")&&(!strcmp(path,"/api/sms/send")||!strcmp(path,"/api/sms/delete")||!strcmp(path,"/api/sms/outbox")||!strcmp(path,"/api/cloud-messages/delete")||!strcmp(path,"/api/cloud-deletes")))return 1;
 return 0;
}
/* Write actions mirrored from the stock dispatcher (service.js); goahead
 * remains the authority for session and field validation. */
static int action_exempt_ad(const char *id){return !strcmp(id,"SET_WEB_LANGUAGE");}
static int valid_hex64(const char *s){size_t i;if(strlen(s)!=64)return 0;for(i=0;i<64;i++)if(!isxdigit((unsigned char)s[i]))return 0;return 1;}
/* Compile-time firmware capabilities. B03 ships with all these disabled.
 * A different firmware must be independently verified before enabling one. */
#ifndef SS_API_L2_MESSAGING
#define SS_API_L2_MESSAGING 0
#endif
#ifndef SS_API_L2_STORAGE
#define SS_API_L2_STORAGE 0
#endif
#ifndef SS_API_L2_HARDWARE
#define SS_API_L2_HARDWARE 0
#endif
static int allowed_l2_action(const char *id){char n[128];if(snprintf(n,sizeof n,"|%s|",id)>=(int)sizeof n)return 0;
 if(SS_API_L2_MESSAGING&&strstr("|SEND_SMS|SAVE_SMS|DELETE_SMS|ALL_DELETE_SMS|SET_MSG_READ|USSD_PROCESS|PBM_CONTACT_ADD|PBM_CONTACT_DEL|STK_PROCESS|",n))return 1;
 if(SS_API_L2_STORAGE&&strstr("|HTTPSHARE_MODE_SET|HTTPSHARE_AUTH_SET|HTTPSHARE_ENTERFOLD|HTTPSHARE_NEW|HTTPSHARE_DEL|HTTPSHARE_FILE_RENAME|GOFORM_HTTPSHARE_CHECK_FILE|DLNA_SETTINGS|DLNA_RESCAN|WIFI_STA_CONTROL|WLAN_SET_STA_REFRESH|WLAN_SET_STA_CON|WLAN_SET_STA_DISCON|WIFI_SPOT_PROFILE_UPDATE|",n))return 1;
 if(SS_API_L2_HARDWARE&&strstr("|MGMT_CONTROL_POWER_ON_SPEED|UNLOCK_NETWORK|SAVE_TSW|",n))return 1;
 return 0;}
static int allowed_write(const char *body,char *gid,size_t cap){static const char *actions="|CONNECT_NETWORK|DISCONNECT_NETWORK|SET_CONNECTION_MODE|SET_BEARER_PREFERENCE|SCAN_NETWORK|SET_NETWORK|APN_PROC_EX|APN_PROC"
 "|SET_WIFI_SSID1_SETTINGS|SET_WIFI_SSID2_SETTINGS|SET_WIFI_INFO|SET_WIFI_SECURITY_INFO|WIFI_WPS_SET|WIFI_MAC_FILTER|SET_WIFI_SLEEP_INFO|SET_AUTO_POWER_SAVE|SET_WIFI_COVERAGE"
 "|DHCP_SETTING|SET_DEVICE_MTU|FW_FORWARD_ADD|FW_FORWARD_DEL|VIRTUAL_SERVER|BASIC_SETTING|ADD_IP_PORT_FILETER_V4V6|DEL_IP_PORT_FILETER_V4V6|ADD_PORT_MAP|DEL_PORT_MAP|DMZ_SETTING|UPNP_SETTING|FW_SYS"
 "|CHANGE_PASSWORD|REBOOT_DEVICE|SHUTDOWN_DEVICE|RESTORE_FACTORY_SETTINGS|RESULT_RESTORE|ENTER_PIN|ENTER_PUK|ENABLE_PIN|DISABLE_PIN|RESET_DATA_COUNTER|FLOW_CALIBRATION_MANUAL|DATA_LIMIT_SETTING|SET_WEB_LANGUAGE|SET_PRIVACY_NOTICE|WEB_WIFI_PASSWORD_INIT_SET|SIM_SWITCH_SIMCARD|SIM_UNLOCK_SIMCARD_SLOT|IF_UPGRADE|SetUpgAutoSetting|SET_UPGRADE_NOTICE|EDIT_HOSTNAME|QUICK_SETUP|QUICK_SETUP_EX|";char needle[128],ad[128];const char *p;if(form_value(body,"goformId",gid,cap))return 0;if(snprintf(needle,sizeof needle,"|%s|",gid)>=(int)sizeof needle||(!strstr(actions,needle)&&!allowed_l2_action(gid)))return 0;for(p=gid;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='_')return 0;if(!action_exempt_ad(gid)&&(form_value(body,"AD",ad,sizeof ad)||!valid_hex64(ad)))return 0;
/* eSIM hard disable (2026-11-03): both soldered ESIM cards are dormant and
 * the only sane slot is the physical one. Reject card_index 1/2 outright;
 * remove this guard to restore stock switch behaviour. */
if(!strcmp(gid,"SIM_SWITCH_SIMCARD")){char idx[16];if(form_value(body,"card_index",idx,sizeof idx)||strcmp(idx,"0"))return 0;}
return 1;}
static void serve_file(int client,const char *req){char path[1024],hdr[512];const char *file,*type,*cache="no-cache";struct stat st;int fd,n;ssize_t nr;char buf[4096];if(!strcmp(req,"/")||!strcmp(req,"/index.html")){file="index.html";type="text/html; charset=utf-8";}else if(!strcmp(req,"/favicon.ico")){file="favicon.ico";type="image/x-icon";}else if(!strncmp(req,"/assets/",8)){file=req+1;if(!* (req+8)||strchr(req+8,'/')||strstr(req,".."))goto bad;if(strstr(file,".js"))type="text/javascript; charset=utf-8";else if(strstr(file,".css"))type="text/css; charset=utf-8";else goto bad;/* Vite 资源名含内容哈希，可长期缓存 */cache="public, max-age=31536000, immutable";}else goto bad;for(const char *p=file;*p;p++)if(!isalnum((unsigned char)*p)&&!strchr("/._-",*p))goto bad;if(snprintf(path,sizeof path,"%s/current/www/%s",base,file)>=(int)sizeof path)goto bad;fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)goto bad;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0||st.st_size>8*1024*1024){close(fd);goto bad;}n=snprintf(hdr,sizeof hdr,"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\nCache-Control: %s\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'\r\nConnection: close\r\n\r\n",type,(long)st.st_size,cache);if(n>0&&(size_t)n<sizeof hdr&&!allsend(client,hdr,(size_t)n))while((nr=read(fd,buf,sizeof buf))>0)if(allsend(client,buf,(size_t)nr))break;close(fd);return;bad:reply(client,404,"Not Found",0,"{\"ok\":false,\"error\":\"not found\"}");}
static void proxy_goform(int client,const char *method,const char *path,const char *cookie,const char *ctype,const char *body,size_t len){int s;struct sockaddr_in a;struct timeval t={5,0};char hdr[4096],buf[4096];int n;ssize_t k;s=socket(AF_INET,SOCK_STREAM,0);if(s<0)goto bad;setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t);setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t);memset(&a,0,sizeof a);a.sin_family=AF_INET;a.sin_port=htons(upstream_port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);if(connect(s,(struct sockaddr*)&a,sizeof a)<0){close(s);goto bad;}n=snprintf(hdr,sizeof hdr,"%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\nCookie: %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n",method,path,cookie,ctype,len);if(n<=0||(size_t)n>=sizeof hdr||allsend(s,hdr,(size_t)n)||allsend(s,body,len)){close(s);goto bad;}while((k=recv(s,buf,sizeof buf,0))>0)if(allsend(client,buf,(size_t)k))break;close(s);return;bad:reply(client,502,"Bad Gateway",0,"{\"ok\":false,\"error\":\"device backend unavailable\"}");}
/* LOGIN 专用转发（2026-11-03）：登录页不再要求手工输入控制令牌。
 * 密码校验仍由原厂 goahead 完成；仅当本次 LOGIN 被原厂确认为成功
 * （HTTP 200 且 body 的 "result" 为 "0" 或 "4"）时，在本服务返回的响应头
 * 附带 X-Control-Token，把控制令牌下发给刚通过管理员密码登录的客户端。
 * 未通过登录的请求者拿不到令牌；/api 与敏感读取的令牌闸门保持不变。
 * 令牌本就随每个已认证请求经局域网明文传输，此响应头不新增暴露面。 */
static int login_result_ok(const char *b){const char *p=b;while((p=strstr(p,"\"result\""))){const char *q=p+8;while(*q==' '||*q=='\t')q++;if(*q!=':'){p+=8;continue;}q++;while(*q==' '||*q=='\t')q++;if(*q=='"'&&(q[1]=='0'||q[1]=='4')&&q[2]=='"')return 1;p+=8;}return 0;}
static void proxy_login(int client,const char *method,const char *path,const char *cookie,const char *ctype,const char *body,size_t len){int s;struct sockaddr_in a;struct timeval t={5,0};char hdr[4096],first[8192],buf[4096];int n;ssize_t k;size_t used=0,he=0;s=socket(AF_INET,SOCK_STREAM,0);if(s<0)goto bad;setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t);setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t);memset(&a,0,sizeof a);a.sin_family=AF_INET;a.sin_port=htons(upstream_port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);if(connect(s,(struct sockaddr*)&a,sizeof a)<0){close(s);goto bad;}n=snprintf(hdr,sizeof hdr,"%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\nCookie: %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n",method,path,cookie,ctype,len);if(n<=0||(size_t)n>=sizeof hdr||allsend(s,hdr,(size_t)n)||allsend(s,body,len)){close(s);goto bad;}
 while(used<sizeof first){k=recv(s,first+used,sizeof first-used,0);if(k<0){if(errno==EINTR)continue;break;}if(k==0)break;used+=(size_t)k;first[used]=0;if(!he&&(he=(size_t)(strstr(first,"\r\n\r\n")?strstr(first,"\r\n\r\n")-first+4:0)))break;}
 while(used<sizeof first-1){k=recv(s,first+used,sizeof first-1-used,0);if(k<0){if(errno==EINTR)continue;break;}if(k==0)break;used+=(size_t)k;}
 first[used]=0; /* 登录响应很小：读到 EOF 再判定，避免头部先到、正文未到的竞态 */
 {char *h=strstr(first,"\r\n\r\n");if(!h){close(s);if(used)allsend(client,first,used);return;}he=(size_t)(h-first)+4;} /* 头异常：原样转发，不下发令牌 */
 if(strstr(first," 200 ")&&used>he&&login_result_ok(first+he)){char out[8192];int m=snprintf(out,sizeof out,"%.*s\r\nX-Control-Token: %s\r\nAccess-Control-Expose-Headers: X-Control-Token\r\n\r\n",(int)(he-4),first,token);if(m>0&&(size_t)m<sizeof out&&used-he<=sizeof buf){allsend(client,out,(size_t)m);allsend(client,first+he,used-he);while((k=recv(s,buf,sizeof buf,0))>0)if(allsend(client,buf,(size_t)k))break;close(s);return;}}
 allsend(client,first,used);while((k=recv(s,buf,sizeof buf,0))>0)if(allsend(client,buf,(size_t)k))break;close(s);return;bad:reply(client,502,"Bad Gateway",0,"{\"ok\":false,\"error\":\"device backend unavailable\"}");}
#if SS_API_L2_STORAGE
#ifndef SD_TICKET_TTL
#define SD_TICKET_TTL 30
#endif
static char sd_ticket[65],sd_ticket_query[512],sd_ticket_cookie[1024];
static struct in_addr sd_ticket_peer;
static time_t sd_ticket_expiry;
static int sd_peer(int fd,struct in_addr *peer){struct sockaddr_in a;socklen_t n=sizeof a;if(getpeername(fd,(struct sockaddr*)&a,&n)||a.sin_family!=AF_INET)return -1;*peer=a.sin_addr;return 0;}
static int sd_random(char *hex){unsigned char bytes[32];static const char h[]="0123456789abcdef";size_t n=0;int fd=open("/dev/urandom",O_RDONLY);if(fd<0)return -1;while(n<sizeof bytes){ssize_t k=read(fd,bytes+n,sizeof bytes-n);if(k<=0){close(fd);return -1;}n+=(size_t)k;}close(fd);for(n=0;n<sizeof bytes;n++){hex[n*2]=h[bytes[n]>>4];hex[n*2+1]=h[bytes[n]&15];}hex[64]=0;return 0;}
static time_t sd_now(void){struct timespec t;return clock_gettime(CLOCK_MONOTONIC,&t)?0:t.tv_sec;}
/* SD streaming is compiled out for the MF936 B03 firmware. The upstream
 * upload handler depends on goahead's current-directory state. Selecting a
 * directory and streaming in one handle() serializes this proxy, but cannot
 * isolate a second client directly accessing :80; hardware validation is
 * required before enabling the capability on a different firmware. */
static int sd_path(const char *q,char *p,size_t cap){size_t i,start=0;if(form_value(q,"path",p,cap)||strncmp(p,"/mmc2/",6)||strlen(p)>=200)return 0;for(i=1;p[i];i++){unsigned char c=(unsigned char)p[i];if(c=='/'){if(i==start+1)return 0;start=i;continue;}if(c<32||c==127||strchr("+\\:*?<>\"'|#&`~%",c))return 0;}if(p[i-1]=='/')return 0;for(i=0;p[i];){size_t j;while(p[i]=='/')i++;j=i;while(p[j]&&p[j]!='/')j++;if((j-i==1&&p[i]=='.')||(j-i==2&&p[i]=='.'&&p[i+1]=='.'))return 0;i=j;}return 1;}
static void sd_issue_ticket(int fd,const char *query,const char *cookie){char decoded[256],out[100];time_t now=sd_now();struct in_addr peer;if(!now||!sd_path(query,decoded,sizeof decoded)||strlen(query)>=sizeof sd_ticket_query||strlen(cookie)>=sizeof sd_ticket_cookie||sd_peer(fd,&peer)||sd_random(sd_ticket)){reply(fd,400,"Bad Request",0,"{\"ok\":false,\"error\":\"invalid SD path or unavailable entropy\"}");return;}strcpy(sd_ticket_query,query);strcpy(sd_ticket_cookie,cookie);sd_ticket_peer=peer;sd_ticket_expiry=now+SD_TICKET_TTL;snprintf(out,sizeof out,"{\"ticket\":\"%s\"}",sd_ticket);reply(fd,200,"OK",0,out);}
static int sd_use_ticket(int fd,const char *query,const char *cookie,char *out,size_t cap){char value[80];struct in_addr peer;time_t now=sd_now();unsigned diff=0;size_t i;if(form_value(query,"ticket",value,sizeof value)||strlen(value)!=64||!sd_ticket[0]||!now||now>=sd_ticket_expiry||sd_peer(fd,&peer)||peer.s_addr!=sd_ticket_peer.s_addr||strcmp(cookie,sd_ticket_cookie)||strlen(sd_ticket_query)>=cap)return 0;for(i=0;i<64;i++)diff|=(unsigned char)value[i]^(unsigned char)sd_ticket[i];if(diff)return 0;strcpy(out,sd_ticket_query);memset(sd_ticket,0,sizeof sd_ticket);sd_ticket_cookie[0]=0;sd_ticket_query[0]=0;sd_ticket_expiry=0;return 1;}
static int sd_encode(const char *s,char *out,size_t cap,int slash){static const char h[]="0123456789ABCDEF";size_t n=0;for(;*s;s++){unsigned char c=(unsigned char)*s;if(isalnum(c)&&c<128){if(n+1>=cap)return -1;out[n++]=(char)c;}else if(strchr("-._~",c)||(slash&&c=='/')){if(n+1>=cap)return -1;out[n++]=(char)c;}else{if(n+3>=cap)return -1;out[n++]='%';out[n++]=h[c>>4];out[n++]=h[c&15];}}out[n]=0;return 0;}
static int sd_socket(void){int s;struct sockaddr_in a;struct timeval t={30,0};s=socket(AF_INET,SOCK_STREAM,0);if(s<0)return -1;setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t);setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t);memset(&a,0,sizeof a);a.sin_family=AF_INET;a.sin_port=htons(upstream_port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);if(connect(s,(struct sockaddr*)&a,sizeof a)<0){close(s);return -1;}return s;}
static int sd_select(const char *folder,const char *cookie,const char *ad){char enc[768],body[1100],hdr[1800],buf[8192],*p;size_t used=0;ssize_t k;int s,n;if(sd_encode(folder,enc,sizeof enc,0))return -1;n=snprintf(body,sizeof body,"isTest=false&goformId=HTTPSHARE_ENTERFOLD&path_SD_CARD=%s&indexPage=1&AD=%s",enc,ad);if(n<0||(size_t)n>=sizeof body)return -1;s=sd_socket();if(s<0)return -1;{int hn=snprintf(hdr,sizeof hdr,"POST /goform/goform_set_cmd_process HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\nCookie: %s\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n",cookie,n);if(hn<0||(size_t)hn>=sizeof hdr||allsend(s,hdr,(size_t)hn)||allsend(s,body,(size_t)n)){close(s);return -1;}}while(used<sizeof buf-1&&(k=recv(s,buf+used,sizeof buf-1-used,0))>0)used+=(size_t)k;close(s);buf[used]=0;if(strncmp(buf,"HTTP/1.",7)||!strstr(buf," 200 ")||!(p=strstr(buf,"\r\n\r\n")))return -1;p=strstr(p+4,"\"result\"");if(!p)return -1;p+=8;while(*p&&isspace((unsigned char)*p))p++;if(*p++!=':')return -1;while(*p&&isspace((unsigned char)*p))p++;return *p=='{'?0:-1;}
static void sd_transfer(int client,const char *method,const char *query,const char *cookie,const char *ad,const char *initial,size_t have,size_t len){char path[256],url[768],hdr[2048],pre[1200],tail[128],folder[256],buf[8192],*end,*name;int s,n;ssize_t k;size_t used=0;time_t now;struct tm tm;char stamp[32],boundary[80],random_hex[65];if(!sd_path(query,path,sizeof path)){reply(client,400,"Bad Request",0,"{\"ok\":false,\"error\":\"invalid SD path\"}");return;}name=strrchr(path,'/')+1;if(!strcmp(method,"POST")){if(sd_random(random_hex))goto bad;if(snprintf(boundary,sizeof boundary,"----Ufi%s",random_hex)>=(int)sizeof boundary)goto bad;strcpy(folder,path);end=strrchr(folder,'/');*end=0;if(sd_select(folder,cookie,ad)){reply(client,502,"Bad Gateway",0,"{\"ok\":false,\"error\":\"cannot select SD directory\"}");return;}if(sd_encode(name,url,sizeof url,0))goto bad;now=time(0);if(!localtime_r(&now,&tm)||!strftime(stamp,sizeof stamp,"%Y-%m-%d %H:%M:%S",&tm))goto bad;n=snprintf(pre,sizeof pre,"--%s\r\nContent-Disposition: form-data; name=\"path_SD_CARD_time\"\r\n\r\n%s\r\n--%s\r\nContent-Disposition: form-data; name=\"path_SD_CARD_time_unix\"\r\n\r\n%ld\r\n--%s\r\nContent-Disposition: form-data; name=\"filename\"; filename=\"%s\"\r\nContent-Type: application/octet-stream\r\n\r\n",boundary,stamp,boundary,(long)now,boundary,name);if(n<0||(size_t)n>=sizeof pre)goto bad;{int tn=snprintf(tail,sizeof tail,"\r\n--%s--\r\n",boundary),hn;size_t remain;if(tn<0||(size_t)tn>=sizeof tail)goto bad;s=sd_socket();if(s<0)goto bad;hn=snprintf(hdr,sizeof hdr,"POST /cgi-bin/%s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\nCookie: %s\r\nContent-Type: multipart/form-data; boundary=%s\r\nContent-Length: %lu\r\n\r\n",url,cookie,boundary,(unsigned long)(len+(size_t)n+(size_t)tn));if(hn<0||(size_t)hn>=sizeof hdr||have>len||allsend(s,hdr,(size_t)hn)||allsend(s,pre,(size_t)n)||allsend(s,initial,have)){close(s);goto bad;}remain=len-have;while(remain){size_t want=remain<sizeof buf?remain:sizeof buf;k=recv(client,buf,want,0);if(k<=0||allsend(s,buf,(size_t)k)){close(s);return;}remain-=(size_t)k;}if(allsend(s,tail,(size_t)tn)){close(s);goto bad;}while(used<sizeof buf-1&&(k=recv(s,buf+used,sizeof buf-1-used,0))>0)used+=(size_t)k;close(s);buf[used]=0;if(strncmp(buf,"HTTP/1.",7)||!strstr(buf," 200 ")||!(end=strstr(buf,"\r\n\r\n"))||!strstr(end+4,"success"))goto bad;reply(client,200,"OK",0,"{\"ok\":true}");return;}}
 if(sd_encode(path,url,sizeof url,1)){goto bad;}s=sd_socket();if(s<0)goto bad;n=snprintf(hdr,sizeof hdr,"GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\nCookie: %s\r\n\r\n",url,cookie);if(n<0||(size_t)n>=sizeof hdr||allsend(s,hdr,(size_t)n)){close(s);goto bad;}while(used<sizeof buf-1){k=recv(s,buf+used,sizeof buf-1-used,0);if(k<=0){close(s);goto bad;}used+=(size_t)k;buf[used]=0;if((end=strstr(buf,"\r\n\r\n")))break;}if(!end||strncmp(buf,"HTTP/1.",7)||!strstr(buf," 200 ")){close(s);goto bad;}/* Require a bounded content length; do not forward upstream headers. */
 {char *cl=strstr(buf,"\r\nContent-Length:"),*q;unsigned long size;size_t first=(size_t)(buf+used-(end+4)),remain;if(!cl||cl>end){close(s);goto bad;}cl+=17;while(*cl==' '||*cl=='\t')cl++;errno=0;size=strtoul(cl,&q,10);if(errno||q==cl||(*q!='\r'&&*q!='\n')||size>MAXSD||first>size){close(s);goto bad;}n=snprintf(hdr,sizeof hdr,"HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Disposition: attachment\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",size);if(n<0||(size_t)n>=sizeof hdr||allsend(client,hdr,(size_t)n)||allsend(client,end+4,first)){close(s);return;}remain=(size_t)size-first;while(remain){size_t want=remain<sizeof buf?remain:sizeof buf;k=recv(s,buf,want,0);if(k<=0||allsend(client,buf,(size_t)k))break;remain-=(size_t)k;}close(s);return;}
bad:reply(client,502,"Bad Gateway",0,"{\"ok\":false,\"error\":\"SD transfer failed\"}");}
#endif
typedef struct { char url[256], token[512], db_path[512]; int enabled, delete_after; } cloud_binding_t;
static char *trim_ws(char *s){char *e;while(*s==' '||*s=='\t')s++;e=s+strlen(s);while(e>s&&(e[-1]==' '||e[-1]=='\t'||e[-1]=='\r'||e[-1]=='\n'))*--e=0;return s;}
static int agent_conf_path(char *p,size_t cap){return snprintf(p,cap,"%s/agent/mf936-agent.conf",base)>=(int)cap?-1:0;}
static int read_cloud_binding(cloud_binding_t *b){char path[512],line[1024];int fd;FILE *f;struct stat st;memset(b,0,sizeof *b);if(agent_conf_path(path,sizeof path))return -1;fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077)){close(fd);return -1;}f=fdopen(fd,"r");if(!f){close(fd);return -1;}while(fgets(line,sizeof line,f)){char *eq=strchr(line,'='),*key,*val;if(!eq)continue;*eq=0;key=trim_ws(line);val=trim_ws(eq+1);if(!strcmp(key,"base_url")){if(strlen(val)>=sizeof b->url){fclose(f);return -1;}strcpy(b->url,val);}else if(!strcmp(key,"api_token")){if(strlen(val)>=sizeof b->token){fclose(f);return -1;}strcpy(b->token,val);}else if(!strcmp(key,"db_path")){if(strlen(val)>=sizeof b->db_path){fclose(f);return -1;}strcpy(b->db_path,val);}else if(!strcmp(key,"cloud_enabled"))b->enabled=!strcmp(val,"1");else if(!strcmp(key,"delete_after_upload"))b->delete_after=!strcmp(val,"1");}if(ferror(f)){fclose(f);return -1;}fclose(f);return 0;}
static int valid_cloud_url(const char *s){const char *h;size_t n;if(strncmp(s,"https://",8))return 0;h=s+8;n=strlen(h);if(n<3||n>240||h[0]=='.'||h[0]=='-'||h[n-1]=='.'||h[n-1]=='-')return 0;for(size_t i=0;i<n;i++){unsigned char c=(unsigned char)h[i];if(!(isalnum(c)||c=='.'||c=='-'))return 0;if(c=='.'&&(i==0||h[i-1]=='.'||h[i-1]=='-'))return 0;if(c=='-'&&(i==0||h[i-1]=='.'||h[i-1]=='-'))return 0;}return strchr(h,'.')!=NULL;}
static int valid_cloud_token(const char *s){size_t n=strlen(s);if(n<16||n>255)return 0;for(size_t i=0;i<n;i++)if((unsigned char)s[i]<0x21||(unsigned char)s[i]>0x7e)return 0;return 1;}
static int write_cloud_binding(const cloud_binding_t *b){char path[512],tmp[560],old[8192],line[1024];int fd,in,failed=0;FILE *src,*dst;struct stat st;size_t used=0;if(agent_conf_path(path,sizeof path)||snprintf(tmp,sizeof tmp,"%s.tmp.%ld",path,(long)getpid())>=(int)sizeof tmp)return -1;in=open(path,O_RDONLY|O_NOFOLLOW);if(in<0||fstat(in,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077)){if(in>=0)close(in);return -1;}src=fdopen(in,"r");if(!src){close(in);return -1;}while(fgets(line,sizeof line,src)){size_t n=strlen(line);if(used+n>=sizeof old){fclose(src);return -1;}memcpy(old+used,line,n);used+=n;}if(ferror(src)){fclose(src);return -1;}fclose(src);old[used]=0;fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return -1;dst=fdopen(fd,"w");if(!dst){close(fd);unlink(tmp);return -1;}char *p=old;while(*p){char *e=strchr(p,'\n');size_t n=e?(size_t)(e-p+1):strlen(p);char copy[1024];if(n>=sizeof copy){fclose(dst);unlink(tmp);return -1;}memcpy(copy,p,n);copy[n]=0;char *eq=strchr(copy,'=');int skip=0;if(eq){*eq=0;char *key=trim_ws(copy);skip=!strcmp(key,"base_url")||!strcmp(key,"api_token")||!strcmp(key,"cloud_enabled")||!strcmp(key,"delete_after_upload");}if(!skip&&fwrite(p,1,n,dst)!=n){fclose(dst);unlink(tmp);return -1;}p+=n;}if(fprintf(dst,"\nbase_url = %s\napi_token = %s\ncloud_enabled = %d\ndelete_after_upload = %d\n",b->enabled?b->url:"",b->enabled?b->token:"",b->enabled,b->enabled?b->delete_after:0)<0)failed=1;if(fflush(dst)||fsync(fileno(dst)))failed=1;if(fclose(dst))failed=1;if(failed){unlink(tmp);return -1;}if(chmod(tmp,0600)||rename(tmp,path)){unlink(tmp);return -1;}return 0;}

static int agent_running(void){char p[512],buf[64],name[64];FILE *f;pid_t pid;snprintf(p,sizeof p,"%s/agent/agent.pid",base);f=fopen(p,"r");if(!f)return 0;if(!fgets(buf,sizeof buf,f)){fclose(f);return 0;}fclose(f);char *e;long v=strtol(buf,&e,10);if(e==buf||v<2||v>INT_MAX)return 0;pid=(pid_t)v;snprintf(p,sizeof p,"/proc/%ld/comm",(long)pid);f=fopen(p,"r");if(!f)return 0;if(!fgets(name,sizeof name,f)){fclose(f);return 0;}fclose(f);name[strcspn(name,"\r\n")]=0;return !strcmp(name,"mf936-agent");}
static int run_agent_ctl(const char *action){char p[512];pid_t pid;int st=0;pid_t waited;if(snprintf(p,sizeof p,"%s/current/bin/agent-control.sh",base)>=(int)sizeof p||access(p,X_OK))return -1;pid=fork();if(pid<0)return -1;if(pid==0){int z=open("/dev/null",O_RDWR);if(z>=0){dup2(z,0);dup2(z,1);dup2(z,2);if(z>2)close(z);}execl("/bin/sh","sh",p,action,(char *)0);_exit(127);}do{waited=waitpid(pid,&st,0);}while(waited<0&&errno==EINTR);return waited==pid&&WIFEXITED(st)?WEXITSTATUS(st):-1;}
static int json_boolean(const char *body,const char *name,int *value){char key[64];int n=snprintf(key,sizeof key,"\"%s\"",name);if(n<0||(size_t)n>=sizeof key)return -1;const char *p=strstr(body,key);if(!p)return 1;p+=n;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;if(*p++!=':')return -1;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;if(!strncmp(p,"true",4)){*value=1;return 0;}if(!strncmp(p,"false",5)){*value=0;return 0;}return -1;}
static void clear_cloud_snapshot(const char *db_path);
static void cloud_binding_endpoint(int fd,const char *method,const char *body,const char *cors){cloud_binding_t b;char out[512],url[256],secret[512];int enabled=0,del=0;if(read_cloud_binding(&b)){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"agent config unavailable\"}");return;}if(!strcmp(method,"GET")){snprintf(out,sizeof out,"{\"ok\":true,\"bound\":%s,\"base_url\":\"%s\",\"token_configured\":%s,\"delete_after_upload\":%s,\"agent_running\":%s}",b.enabled?"true":"false",b.enabled?b.url:"",b.enabled&&b.token[0]?"true":"false",b.enabled&&b.delete_after?"true":"false",agent_running()?"true":"false");reply(fd,200,"OK",cors,out);return;}if(strcmp(method,"POST")){reply(fd,405,"Method Not Allowed",cors,"{\"ok\":false,\"error\":\"method not allowed\"}");return;}int rc=json_boolean(body,"enabled",&enabled);if(rc||!strstr(body,"\"enabled\"")){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"enabled must be boolean\"}");return;}if(!enabled){if(agent_running()&&run_agent_ctl("stop")){reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"agent stop failed\"}");return;}clear_cloud_snapshot(b.db_path);b.enabled=0;b.url[0]=b.token[0]=0;b.delete_after=0;if(write_cloud_binding(&b)){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"cannot save local mode\"}");return;}reply(fd,200,"OK",cors,"{\"ok\":true,\"bound\":false,\"agent_running\":false}");return;}if(json_field(body,"base_url",url,sizeof url)||!valid_cloud_url(url)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"base_url must be an https domain\"}");return;}int th=json_field(body,"api_token",secret,sizeof secret);if(th<0){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid token field\"}");return;}if(th==1||!secret[0]){if(!b.enabled||!valid_cloud_token(b.token)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"device token required\"}");return;}strcpy(secret,b.token);}if(!valid_cloud_token(secret)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"device token must be 16-255 printable characters\"}");return;}rc=json_boolean(body,"delete_after_upload",&del);if(rc<0){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"delete_after_upload must be boolean\"}");return;}if(agent_running()&&run_agent_ctl("stop")){reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"agent stop failed\"}");return;}clear_cloud_snapshot(b.db_path);b.enabled=1;b.delete_after=del;strcpy(b.url,url);strcpy(b.token,secret);if(write_cloud_binding(&b)){memset(secret,0,sizeof secret);reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"cannot save cloud binding\"}");return;}if(run_agent_ctl("start")){memset(secret,0,sizeof secret);memset(b.token,0,sizeof b.token);reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"binding saved but agent failed to start; inspect agent.log\"}");return;}snprintf(out,sizeof out,"{\"ok\":true,\"bound\":true,\"base_url\":\"%s\",\"token_configured\":true,\"delete_after_upload\":%s,\"agent_running\":true}",b.url,b.delete_after?"true":"false");memset(secret,0,sizeof secret);memset(b.token,0,sizeof b.token);reply(fd,200,"OK",cors,out);}

static int valid_agent_db_path(const char *db_path){
 char expected[512];
 if(!db_path||!*db_path||strstr(db_path,"/../")||db_path[strlen(db_path)-1]=='/')return 0;
 if(!strcmp(db_path,"/zfota/mf936-agent/agent-data"))return 1;
 return snprintf(expected,sizeof expected,"%s/agent/",base)<(int)sizeof expected&&
        !strncmp(db_path,expected,strlen(expected));
}
/* 云端消息快照由 agent 通过已校验证书的 HTTPS 连接拉取；本地接口只在云端绑定时
 * 暴露缓存，且继续受本服务 Bearer 控制令牌保护，不把云端设备令牌交给浏览器。 */
static void cloud_messages_endpoint(int fd,const char *method,const char *cors){
  cloud_binding_t b;char path[1024];struct stat st;int f;size_t cap=300000,used=0;char *data;
  if(strcmp(method,"GET")){reply(fd,405,"Method Not Allowed",cors,"{\"ok\":false,\"error\":\"method not allowed\"}");return;}
  if(read_cloud_binding(&b)||!b.enabled||!b.db_path[0]){reply(fd,409,"Conflict",cors,"{\"ok\":false,\"error\":\"cloud mode is not enabled\"}");return;}
  if(!valid_agent_db_path(b.db_path)){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"invalid cloud cache path\"}");return;}
  if(snprintf(path,sizeof path,"%s/cloud_messages.json",b.db_path)>=(int)sizeof path){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"cloud cache path too long\"}");return;}
  f=open(path,O_RDONLY|O_NOFOLLOW);if(f<0){reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"cloud messages are not synced yet\"}");return;}
  if(fstat(f,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077)||st.st_size<=0||(size_t)st.st_size>cap){close(f);reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"cloud cache unavailable\"}");return;}
  data=malloc((size_t)st.st_size+1);if(!data){close(f);reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"out of memory\"}");return;}
  while(used<(size_t)st.st_size){ssize_t n=read(f,data+used,(size_t)st.st_size-used);if(n<0&&errno==EINTR)continue;if(n<=0)break;used+=(size_t)n;}
  close(f);data[used]=0;if(used!=(size_t)st.st_size){free(data);reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"cloud cache read failed\"}");return;}
  reply(fd,200,"OK",cors,data);free(data);
}

static int cloud_delete_dir(char *p,size_t cap){const char *root=getenv("SS_API_FOTA_ROOT");if(!root||!*root)root="/zfota/mf936-agent";return snprintf(p,cap,"%s/cloud-deletes",root)>=(int)cap?-1:0;}
static int valid_cloud_msg_id(const char *id){size_t n=strlen(id);if(!n||n>63)return 0;for(size_t i=0;i<n;i++)if(!(isalnum((unsigned char)id[i])||id[i]=='_'||id[i]=='-'))return 0;return 1;}
static void cloud_delete_queue_endpoint(int fd,const char *method,const char *path,const char *body,const char *cors){
 cloud_binding_t binding;char dir[512],id[64],file[640],tmp[680];
 if(read_cloud_binding(&binding)||!binding.enabled){reply(fd,409,"Conflict",cors,"{\"ok\":false,\"error\":\"cloud mode is not enabled\"}");return;}
 if(cloud_delete_dir(dir,sizeof dir)||(mkdir(dir,0700)&&errno!=EEXIST)){reply(fd,503,"Service Unavailable",cors,"{\"ok\":false,\"error\":\"cloud delete queue unavailable\"}");return;}
 if(!strcmp(method,"POST")&&!strcmp(path,"/api/cloud-messages/delete")){
  if(json_field(body,"id",id,sizeof id)||!valid_cloud_msg_id(id)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid message id\"}");return;}
  if(snprintf(file,sizeof file,"%s/%s.json",dir,id)>=(int)sizeof file){reply(fd,400,"Bad Request",cors,"{\"ok\":false}");return;}
  if(access(file,F_OK)==0){reply(fd,200,"OK",cors,"{\"ok\":true,\"queued\":true}");return;}
  DIR *d=opendir(dir);if(!d){reply(fd,503,"Service Unavailable",cors,"{\"ok\":false}");return;}int count=0;struct dirent *e;while((e=readdir(d)))if(strstr(e->d_name,".json")&&strlen(e->d_name)>5)count++;closedir(d);
  if(count>=200){reply(fd,507,"Insufficient Storage",cors,"{\"ok\":false,\"error\":\"cloud delete queue is full\"}");return;}
  int k=snprintf(tmp,sizeof tmp,"%s/.%s.%ld.tmp",dir,id,(long)getpid());if(k<0||k>=(int)sizeof tmp){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}
  int f=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(f<0){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}char doc[96];k=snprintf(doc,sizeof doc,"{\"id\":\"%s\"}",id);int ok=k>0&&write(f,doc,(size_t)k)==k&&fsync(f)==0&&close(f)==0&&rename(tmp,file)==0;if(!ok){close(f);unlink(tmp);reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}reply(fd,200,"OK",cors,"{\"ok\":true,\"queued\":true}");return;
 }
 if(!strcmp(method,"GET")&&!strcmp(path,"/api/cloud-deletes")){
  char out[8192],*p=out;size_t left=sizeof out;p+=snprintf(p,left,"{\"ok\":true,\"ids\":[");left=sizeof out-(size_t)(p-out);DIR *d=opendir(dir);int first=1,n=0;if(d){struct dirent *e;while((e=readdir(d))&&n<50){size_t z=strlen(e->d_name);if(z<6||strcmp(e->d_name+z-5,".json"))continue;char name[64];if(z-5>=sizeof name)continue;memcpy(name,e->d_name,z-5);name[z-5]=0;if(!valid_cloud_msg_id(name))continue;int k=snprintf(p,left,"%s\"%s\"",first?"":",",name);if(k<0||(size_t)k>=left)break;p+=k;left-=(size_t)k;first=0;n++;}closedir(d);}snprintf(p,left,"]}");reply(fd,200,"OK",cors,out);return;
 }
 if(!strcmp(method,"POST")&&!strcmp(path,"/api/cloud-deletes")){
  if(json_field(body,"id",id,sizeof id)||!valid_cloud_msg_id(id)||snprintf(file,sizeof file,"%s/%s.json",dir,id)>=(int)sizeof file){reply(fd,400,"Bad Request",cors,"{\"ok\":false}");return;}if(unlink(file)&&errno!=ENOENT){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false}");return;}reply(fd,200,"OK",cors,"{\"ok\":true}");return;
 }
 reply(fd,404,"Not Found",cors,"{\"ok\":false}");
}
static void clear_cloud_snapshot(const char *db_path){
  char path[1024],dir[512];
  if(valid_agent_db_path(db_path)&&snprintf(path,sizeof path,"%s/cloud_messages.json",db_path)<(int)sizeof path)unlink(path);
  if(!cloud_delete_dir(dir,sizeof dir)){
    DIR *d=opendir(dir);if(d){struct dirent *e;while((e=readdir(d))){size_t n=strlen(e->d_name);if(n>5&&!strcmp(e->d_name+n-5,".json")){char q[640];if(snprintf(q,sizeof q,"%s/%s",dir,e->d_name)<(int)sizeof q)unlink(q);}}closedir(d);}
  }
}

/* 设备诊断只读 API。命令端点接受固定命令 ID，不接受 shell 文本。 */
typedef struct { int pid; unsigned long rss_kb; char name[64], state[8]; } diag_proc_t;
static int diag_proc_cmp(const void *a,const void *b){const diag_proc_t *x=a,*y=b;return x->rss_kb<y->rss_kb?1:x->rss_kb>y->rss_kb?-1:0;}
static unsigned long diag_kb(const char *path,const char *key){FILE *f=fopen(path,"r");char line[256],name[64];unsigned long value=0;if(!f)return 0;while(fgets(line,sizeof line,f)){if(sscanf(line,"%63[^:]: %lu",name,&value)==2&&!strcmp(name,key))break;value=0;}fclose(f);return value;}
static int diag_cpu_counters(unsigned long long *total,unsigned long long *idle){FILE *f=fopen("/proc/stat","r");char line[256],label[8];unsigned long long v[8]={0};int n;if(!f)return -1;if(!fgets(line,sizeof line,f)){fclose(f);return -1;}fclose(f);n=sscanf(line,"%7s %llu %llu %llu %llu %llu %llu %llu %llu",label,&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&v[7]);if(n<5||strcmp(label,"cpu"))return -1;*total=0;for(int i=0;i<n-1;i++)*total+=v[i];*idle=v[3]+(n>5?v[4]:0);return 0;}
static int diag_cpu_usage(double *usage){static unsigned long long prev_total,prev_idle;unsigned long long total,idle,dt,di;if(!prev_total){unsigned long long first_total,first_idle;struct timespec pause={0,200000000};if(diag_cpu_counters(&first_total,&first_idle))return -1;nanosleep(&pause,NULL);if(diag_cpu_counters(&total,&idle))return -1;dt=total-first_total;di=idle-first_idle;}else{if(diag_cpu_counters(&total,&idle))return -1;dt=total-prev_total;di=idle>=prev_idle?idle-prev_idle:0;}prev_total=total;prev_idle=idle;if(!dt)return -1;*usage=(double)(dt>di?dt-di:0)*100.0/(double)dt;if(*usage>100.0)*usage=100.0;return 0;}
static void diag_cpu_identity(char *model,size_t model_cap,char *hardware,size_t hardware_cap,unsigned *cores,unsigned *mhz,unsigned *max_mhz){FILE *f=fopen("/proc/cpuinfo","r");char line[256];*cores=0;*mhz=*max_mhz=0;snprintf(model,model_cap,"未知");snprintf(hardware,hardware_cap,"未知");if(f){while(fgets(line,sizeof line,f)){char *colon=strchr(line,':');if(!colon)continue;*colon++=0;char *key=line;while(*key==' '||*key=='\t')key++;size_t kn=strlen(key);while(kn&&(key[kn-1]==' '||key[kn-1]=='\t'))key[--kn]=0;while(*colon==' '||*colon=='\t')colon++;colon[strcspn(colon,"\r\n")]=0;size_t n=strlen(colon);while(n&&(colon[n-1]==' '||colon[n-1]=='\t'))colon[--n]=0;if(!strcmp(key,"processor"))*cores+=1;else if(!strcasecmp(key,"Processor")){snprintf(model,model_cap,"%s",colon);if(!*cores)*cores=1;}else if(!strcasecmp(key,"Hardware"))snprintf(hardware,hardware_cap,"%s",colon);}fclose(f);}unsigned long khz=0;f=fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq","r");if(f){if(fscanf(f,"%lu",&khz)==1)*mhz=(unsigned)(khz/1000);fclose(f);}f=fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq","r");if(f){if(fscanf(f,"%lu",&khz)==1)*max_mhz=(unsigned)(khz/1000);fclose(f);}}
static int diag_mount_info(const char *path,char *fstype,size_t cap){FILE *f=fopen("/proc/mounts","r");char line[512],dev[128],mnt[128],fs[64],opts[256];int found=-1,ro=0;if(!f)return -1;while(fgets(line,sizeof line,f)){if(sscanf(line,"%127s %127s %63s %255s",dev,mnt,fs,opts)!=4||strcmp(mnt,path))continue;found=0;ro=0;if(!strcmp(opts,"ro")||!strncmp(opts,"ro,",3)||strstr(opts,",ro,")||(strlen(opts)>3&&!strcmp(opts+strlen(opts)-3,",ro")))ro=1;if(fstype&&cap)snprintf(fstype,cap,"%s",fs);}fclose(f);return found<0?-1:ro;}
static void diag_storage_json(char *out,size_t cap,const char *label,const char *path,int memory_backed){struct statvfs s;char fs[64]="unknown";int ro=diag_mount_info(path,fs,sizeof fs);if(statvfs(path,&s)){snprintf(out,cap,"{\"label\":\"%s\",\"mount\":\"%s\",\"filesystem\":\"%s\",\"read_only\":%s,\"memory_backed\":%s,\"available\":false,\"capacity_unbounded\":false}",label,path,fs,ro<0?"null":ro?"true":"false",memory_backed?"true":"false");return;}unsigned long long total=(unsigned long long)s.f_blocks*s.f_frsize,freeb=(unsigned long long)s.f_bavail*s.f_frsize;snprintf(out,cap,"{\"label\":\"%s\",\"mount\":\"%s\",\"filesystem\":\"%s\",\"read_only\":%s,\"memory_backed\":%s,\"available\":%s,\"capacity_unbounded\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu,\"used_bytes\":%llu,\"used_percent\":%u}",label,path,fs,ro<0?"null":ro?"true":"false",memory_backed?"true":"false",total?"true":"false",memory_backed&&!total?"true":"false",total,freeb,total>freeb?total-freeb:0,total?(unsigned)(((total-freeb)*100)/total):0);}
static void diagnostics_endpoint(int fd,const char *method,const char *cors){
  static const struct {const char *label,*path;int memory_backed;} mounts[]={
    {"系统根分区","/",0},{"固件镜像","/mnt/imagefs",0},{"固件资源","/mnt/resource",0},
    {"原厂数据","/mnt/yaffs",0},{"用户数据","/mnt/userdata",0},{"设备只读配置","/mnt/nvrofs",0},
    {"FOTA 升级分区","/zfota",0},{"临时内存盘","/tmp",1}
  };
  char out[8192],storage[2400],item[400],path[256],line[256],state[8],name[64],load[96]="",cpu_model[128],cpu_hardware[128],cpu_json[500],cpu_usage_json[24]="null",cpu_mhz_json[24]="null",cpu_max_mhz_json[24]="null";
  FILE *f;DIR *d;struct dirent *de;diag_proc_t procs[128];size_t count=0,storage_used=0;
  unsigned long mt=diag_kb("/proc/meminfo","MemTotal"),ma=diag_kb("/proc/meminfo","MemAvailable"),mf=diag_kb("/proc/meminfo","MemFree"),buffers=diag_kb("/proc/meminfo","Buffers"),cached=diag_kb("/proc/meminfo","Cached"),st=diag_kb("/proc/meminfo","SwapTotal"),sf=diag_kb("/proc/meminfo","SwapFree");
  unsigned cores=0,cpu_mhz=0,cpu_max_mhz=0;double cpu_usage=0,up=0;int available_estimated=(ma==0);if(available_estimated)ma=mf+buffers+cached;
  if(strcmp(method,"GET")){reply(fd,405,"Method Not Allowed",cors,"{\"ok\":false,\"error\":\"method not allowed\"}");return;}
  diag_cpu_identity(cpu_model,sizeof cpu_model,cpu_hardware,sizeof cpu_hardware,&cores,&cpu_mhz,&cpu_max_mhz);if(!diag_cpu_usage(&cpu_usage))snprintf(cpu_usage_json,sizeof cpu_usage_json,"%.1f",cpu_usage);if(cpu_mhz)snprintf(cpu_mhz_json,sizeof cpu_mhz_json,"%u",cpu_mhz);if(cpu_max_mhz)snprintf(cpu_max_mhz_json,sizeof cpu_max_mhz_json,"%u",cpu_max_mhz);snprintf(cpu_json,sizeof cpu_json,"{\"model\":\"%s\",\"hardware\":\"%s\",\"cores\":%u,\"usage_percent\":%s,\"frequency_mhz\":%s,\"max_frequency_mhz\":%s}",cpu_model,cpu_hardware,cores,cpu_usage_json,cpu_mhz_json,cpu_max_mhz_json);
  f=fopen("/proc/uptime","r");if(f){fscanf(f,"%lf",&up);fclose(f);}f=fopen("/proc/loadavg","r");if(f){if(fgets(load,sizeof load,f))load[strcspn(load,"\r\n")]=0;fclose(f);}
  for(size_t i=0;i<sizeof mounts/sizeof mounts[0];i++){diag_storage_json(item,sizeof item,mounts[i].label,mounts[i].path,mounts[i].memory_backed);int n=snprintf(storage+storage_used,sizeof storage-storage_used,"%s%s",i?",":"",item);if(n<0||(size_t)n>=sizeof storage-storage_used)break;storage_used+=(size_t)n;}
  d=opendir("/proc");if(d){while((de=readdir(d))&&count<sizeof procs/sizeof procs[0]){char *e;long pid=strtol(de->d_name,&e,10);if(!pid||*e)continue;snprintf(path,sizeof path,"/proc/%ld/status",pid);f=fopen(path,"r");if(!f)continue;name[0]=state[0]=0;unsigned long rss=0;while(fgets(line,sizeof line,f)){if(!strncmp(line,"Name:",5))sscanf(line+5,"%63s",name);else if(!strncmp(line,"State:",6))sscanf(line+6,"%7s",state);else if(!strncmp(line,"VmRSS:",6))sscanf(line+6,"%lu",&rss);}fclose(f);if(!name[0])continue;for(char *c=name;*c;c++)if(!(isalnum((unsigned char)*c)||*c=='_'||*c=='-'||*c=='.'))*c='_';procs[count].pid=(int)pid;procs[count].rss_kb=rss;snprintf(procs[count].name,sizeof procs[count].name,"%s",name);snprintf(procs[count].state,sizeof procs[count].state,"%s",state);count++;}closedir(d);}qsort(procs,count,sizeof procs[0],diag_proc_cmp);
  size_t used=(size_t)snprintf(out,sizeof out,"{\"ok\":true,\"cpu\":%s,\"memory\":{\"total_kb\":%lu,\"available_kb\":%lu,\"available_estimated\":%s,\"free_kb\":%lu,\"used_kb\":%lu,\"swap_total_kb\":%lu,\"swap_free_kb\":%lu},\"storage\":[%s],\"uptime_seconds\":%.0f,\"load\":\"%s\",\"process_count\":%lu,\"services\":[",cpu_json,mt,ma,available_estimated?"true":"false",mf,mt>ma?mt-ma:0,st,sf,storage,up,load,(unsigned long)count);
  const char *services[]={"ss-api","mf936-agent","goahead","pppd","adbd","dnsmasq","hostapd"};for(size_t i=0;i<sizeof services/sizeof services[0]&&used<sizeof out;i++){int running=0;for(size_t j=0;j<count;j++)if(!strcmp(procs[j].name,services[i])){running=1;break;}used+=(size_t)snprintf(out+used,sizeof out-used,"%s{\"name\":\"%s\",\"running\":%s}",i?",":"",services[i],running?"true":"false");}used+=(size_t)snprintf(out+used,sizeof out-used,"],\"processes\":[");size_t shown=count<40?count:40;for(size_t i=0;i<shown&&used<sizeof out;i++)used+=(size_t)snprintf(out+used,sizeof out-used,"%s{\"pid\":%d,\"name\":\"%s\",\"state\":\"%s\",\"rss_kb\":%lu}",i?",":"",procs[i].pid,procs[i].name,procs[i].state,procs[i].rss_kb);snprintf(out+(used<sizeof out?used:sizeof out-1),used<sizeof out?sizeof out-used:1,"]}");reply(fd,200,"OK",cors,out);
}
static int diag_command_id(const char *body,char *id,size_t cap){int r=json_field(body,"command",id,cap);if(r)return -1;const char *allowed[]={"memory","storage","processes","services","network","uptime"};for(size_t i=0;i<sizeof allowed/sizeof allowed[0];i++)if(!strcmp(id,allowed[i]))return 0;return -1;}
static void diag_command_endpoint(int fd,const char *method,const char *body,const char *cors){char id[32],out[5000],escaped[10000];const char *cmd=0;if(strcmp(method,"POST")){reply(fd,405,"Method Not Allowed",cors,"{\"ok\":false,\"error\":\"method not allowed\"}");return;}if(diag_command_id(body,id,sizeof id)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"unknown diagnostic command\"}");return;}if(!strcmp(id,"memory"))cmd="cat /proc/meminfo";else if(!strcmp(id,"storage"))cmd="df -k / /mnt/userdata";else if(!strcmp(id,"processes"))cmd="ps";else if(!strcmp(id,"services"))cmd="for n in ss-api mf936-agent goahead pppd adbd dnsmasq hostapd; do pidof $n >/dev/null 2>&1 && echo $n: running || echo $n: stopped; done";else if(!strcmp(id,"network"))cmd="ip addr 2>/dev/null || ifconfig";else cmd="cat /proc/uptime; cat /proc/loadavg";int p[2];if(pipe(p)){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"pipe failed\"}");return;}pid_t child=fork();if(child<0){close(p[0]);close(p[1]);reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"fork failed\"}");return;}if(child==0){dup2(p[1],1);dup2(p[1],2);close(p[0]);close(p[1]);execl("/bin/sh","sh","-c",cmd,(char *)0);_exit(127);}close(p[1]);size_t n=0;long deadline=mstime()+3500;while(n<sizeof out-1&&mstime()<deadline){struct pollfd pf={p[0],POLLIN,0};int wait=(int)(deadline-mstime());int ready=poll(&pf,1,wait);if(ready<=0)break;ssize_t k=read(p[0],out+n,sizeof out-1-n);if(k<=0)break;n+=(size_t)k;}close(p[0]);kill(child,SIGTERM);int ws;while(waitpid(child,&ws,0)<0&&errno==EINTR){}out[n]=0;size_t e=0;for(size_t i=0;i<n&&e+6<sizeof escaped;i++){unsigned char c=out[i];if(c=='"'||c=='\\'){escaped[e++]='\\';escaped[e++]=(char)c;}else if(c=='\n'){escaped[e++]='\\';escaped[e++]='n';}else if(c=='\r'){escaped[e++]='\\';escaped[e++]='r';}else if(c=='\t'){escaped[e++]='\\';escaped[e++]='t';}else if(c>=32)escaped[e++]=(char)c;}escaped[e]=0;char response[10500];snprintf(response,sizeof response,"{\"ok\":true,\"command\":\"%s\",\"output\":\"%s\"}",id,escaped);reply(fd,200,"OK",cors,response);}

static void handle(int fd){char b[MAXREQ+1],method[16],path[2048],version[16],auth[160]="",org[256]="",ctype[128]="",host[160]="",cookie[1024]="",devicead[128]="",*h,*line,*end,*body;size_t n=0,head=0,clen=0;int gotlen=0,hasorg=0,hasauth=0,hasctype=0,hashost=0,hascookie=0,hasdevicead=0,te=0;const char *cors=0;struct timeval t={5,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t);setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t);
 g_send_deadline=mstime()+SEND_BUDGET_MS;
 /* 头部读取受总预算约束（#14）：慢滴漏不再无限占用串行服务 */
 long hdr_deadline=mstime()+HDR_BUDGET_MS;
 while(n<MAXREQ){int k=recv_bounded(fd,b+n,MAXREQ-n,hdr_deadline);if(k<=0){if(n&&g_send_deadline){reply(fd,408,"Request Timeout",0,"{\"ok\":false,\"error\":\"request timeout\"}");}return;}n+=(size_t)k;b[n]=0;h=strstr(b,"\r\n\r\n");if(h){if(memchr(b,0,(size_t)(h-b)))return;head=(size_t)(h-b)+4;break;}if(memchr(b,0,n))return;}if(!head){reply(fd,400,"Bad Request",0,"{\"ok\":false,\"error\":\"bad request\"}");return;}body=b+head;*h=0;line=b;end=strstr(line,"\r\n");if(!end)return;*end=0;if(sscanf(line,"%15s %2047s %15s",method,path,version)!=3||strcmp(version,"HTTP/1.1"))return;line=end+2;while(*line){char *colon,*val;end=strstr(line,"\r\n");if(end)*end=0;colon=strchr(line,':');if(!colon)return;*colon=0;val=colon+1;while(*val==' '||*val=='\t')val++;{char *z=val+strlen(val);while(z>val&&(z[-1]==' '||z[-1]=='\t'))*--z=0;}if(!strcasecmp(line,"Authorization")){if(hasauth++||strlen(val)>=sizeof auth)return;strcpy(auth,val);}else if(!strcasecmp(line,"Origin")){if(hasorg++||strlen(val)>=sizeof org)return;strcpy(org,val);}else if(!strcasecmp(line,"Content-Type")){if(hasctype++||strlen(val)>=sizeof ctype)return;strcpy(ctype,val);}else if(!strcasecmp(line,"Host")){if(hashost++||strlen(val)>=sizeof host)return;strcpy(host,val);}else if(!strcasecmp(line,"Cookie")){if(hascookie++||strlen(val)>=sizeof cookie)return;strcpy(cookie,val);}else if(!strcasecmp(line,"X-Device-AD")){if(hasdevicead++||strlen(val)>=sizeof devicead)return;strcpy(devicead,val);}else if(!strcasecmp(line,"Content-Length")){char *q;unsigned long l;if(gotlen++)return;for(q=val;*q;q++)if(!isdigit((unsigned char)*q))return;if(!*val)return;errno=0;l=strtoul(val,&q,10);if(errno||*q||l>MAXSD)return;clen=(size_t)l;}else if(!strcasecmp(line,"Transfer-Encoding"))te=1;if(!end)break;line=end+2;}
 if(!hasauth&&hascookie){const char *p=strstr(cookie,"UFIControlToken=");if(p){char value[65];size_t i=0;p+=sizeof("UFIControlToken=")-1;while(p[i]&&p[i]!=';'&&i<64){value[i]=p[i];i++;}value[i]=0;if(i==64&&(p[i]==';'||p[i]==0)&&equal_token(value))snprintf(auth,sizeof auth,"Bearer %s",value);}}
 if(te||!hashost||!request_host_allowed(host)||(hasorg&&!origin_match(org))){reply(fd,403,"Forbidden",0,"{\"ok\":false,\"error\":\"forbidden\"}");return;}if(hasorg)cors=origin_match(org);if(!strcmp(method,"OPTIONS")){if(!cors||sms_only){reply(fd,403,"Forbidden",0,"{\"ok\":false,\"error\":\"forbidden\"}");return;}preflight(fd,cors);return;}
 if(!strcmp(method,"POST")){if(!gotlen){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"expected JSON\"}");return;}}else if(clen){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"unexpected body\"}");return;}
 if(!strncmp(path,"/api/sd/file?",13)){
#if SS_API_L2_STORAGE
   char ticket_query[512];if(strcmp(method,"GET")||!hascookie||!sd_use_ticket(fd,path+13,cookie,ticket_query,sizeof ticket_query)){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"invalid or expired download ticket\"}");return;}sd_transfer(fd,"GET",ticket_query,cookie,"","",0,0);return;
#else
   reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"SD capability disabled\"}");return;
#endif
 }
 if(!strncmp(path,"/api/sd/upload?",15)||!strncmp(path,"/api/sd/download?",17)){
   int upload=!strncmp(path,"/api/sd/upload?",15);size_t prefix=upload?15:17;
   if(strncmp(auth,"Bearer ",7)||!equal_token(auth+7)){reply(fd,401,"Unauthorized",cors,"{\"ok\":false,\"error\":\"unauthorized\"}");return;}
   if(!SS_API_L2_STORAGE){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"SD capability disabled\"}");return;}
#if SS_API_L2_STORAGE
   if(!hascookie||(upload&&(!hasorg||!hasdevicead||!valid_hex64(devicead)||strcmp(ctype,"application/octet-stream")||strcmp(method,"POST")||!gotlen))||(!upload&&strcmp(method,"GET"))){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"invalid SD transfer request\"}");return;}
   sd_transfer(fd,method,path+prefix,cookie,devicead,body,n-head,clen);return;
#else
   (void)upload;(void)prefix;(void)hasdevicead;
#endif
 }
 if(clen>MAXBODY){reply(fd,413,"Payload Too Large",cors,"{\"ok\":false,\"error\":\"body too large\"}");return;}
 long body_deadline=mstime()+BODY_BUDGET_MS;
 while(n-head<clen&&n<MAXREQ){int k=recv_bounded(fd,b+n,MAXREQ-n,body_deadline);if(k<=0){if(g_send_deadline)reply(fd,408,"Request Timeout",cors,"{\"ok\":false,\"error\":\"request timeout\"}");return;}if(memchr(b+n,0,(size_t)k))return;n+=(size_t)k;}if(n-head!=clen||memchr(body,0,clen))return;body[clen]=0;
 if(sms_only&&!sms_only_route(method,path,auth,body)){reply(fd,404,"Not Found",0,"{\"ok\":false,\"error\":\"not found\"}");return;}
 if(!strcmp(path,"/api/sd/ticket")){
   if(strncmp(auth,"Bearer ",7)||!equal_token(auth+7)){reply(fd,401,"Unauthorized",cors,"{\"ok\":false,\"error\":\"unauthorized\"}");return;}
   if(!SS_API_L2_STORAGE){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"SD capability disabled\"}");return;}
#if SS_API_L2_STORAGE
   if(strcmp(method,"POST")||!hasorg||!hascookie||strcmp(ctype,"application/x-www-form-urlencoded")){reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"invalid ticket request\"}");return;}
   sd_issue_ticket(fd,body,cookie);return;
#endif
 }
 if(!strncmp(path,"/goform/",8)){
   if(!strcmp(method,"GET")&&!strncmp(path,"/goform/goform_get_cmd_process?",31)&&allowed_query(path+31)){if(!public_query(path+31)&&(strncmp(auth,"Bearer ",7)||!equal_token(auth+7))){reply(fd,401,"Unauthorized",cors,"{\"ok\":false,\"error\":\"control token required\"}");return;}proxy_goform(fd,method,path,cookie,ctype,body,clen);return;}
   if(!strcmp(method,"POST")&&!strcmp(path,"/goform/goform_set_cmd_process")&&hasorg&&!strncasecmp(ctype,"application/x-www-form-urlencoded",33)){
     /* LOGIN and LOGOUT keep their strict shape checks and need no cookie or
      * AD; every other mirrored action needs a device session cookie and a
      * well-formed AD token.  Business validation stays with goahead.
      * LOGIN 响应在原厂确认成功时附带控制令牌（登录页不再手工输入）。 */
     if(allowed_login_form(body)){char gid[32];if(!form_value(body,"goformId",gid,sizeof gid)){if(!strcmp(gid,"LOGIN")){proxy_login(fd,method,path,cookie,ctype,body,clen);return;}if(!strncmp(auth,"Bearer ",7)&&equal_token(auth+7)){proxy_goform(fd,method,path,cookie,ctype,body,clen);return;}}}
     {char gid[64];if(hascookie&&!strncmp(auth,"Bearer ",7)&&equal_token(auth+7)&&allowed_write(body,gid,sizeof gid)){proxy_goform(fd,method,path,cookie,ctype,body,clen);return;}}
   }
   reply(fd,403,"Forbidden",cors,"{\"ok\":false,\"error\":\"device setting is available in original UI\"}");return;
 }
 if(!strncmp(path,"/api/",5)){
   if(strncmp(auth,"Bearer ",7)||!equal_token(auth+7)){reply(fd,401,"Unauthorized",cors,"{\"ok\":false,\"error\":\"unauthorized\"}");return;}
   if(!strcmp(method,"POST")&&(strncasecmp(ctype,"application/json",16)||(ctype[16]&&ctype[16]!=';'&&ctype[16]!=' '))){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"expected JSON\"}");return;}
 } else if(!strcmp(method,"GET")){serve_file(fd,path);return;}

 if(!strcmp(path,"/api/cloud-binding")){cloud_binding_endpoint(fd,method,body,cors);return;}
 if(!strcmp(path,"/api/cloud-messages")){cloud_messages_endpoint(fd,method,cors);return;}
 if(!strcmp(path,"/api/cloud-deletes")||!strcmp(path,"/api/cloud-messages/delete")){cloud_delete_queue_endpoint(fd,method,path,body,cors);return;}
 if(!strcmp(path,"/api/diagnostics")){diagnostics_endpoint(fd,method,cors);return;}
 if(!strcmp(path,"/api/diagnostics/command")){diag_command_endpoint(fd,method,body,cors);return;}

 /* ---- AT 短信 API（统一 Bearer 认证，含 loopback 也不豁免） ---- */
 if(!strncmp(path,"/api/sms/",9)){
   static char sms_out[40000];
   if(!strncmp(path,"/api/sms/outbox",15)){sms_outbox_endpoint(fd,method,path,body,cors);return;}
   if(!strcmp(method,"GET")&&(!strncmp(path,"/api/sms/list",13)&&(!path[13]||path[13]=='?'))){
     int unread=strstr(path,"stat=unread")!=0;
     if(at_sms_list(unread,sms_out,sizeof sms_out))reply(fd,503,"Service Unavailable",cors,sms_out);
     else reply(fd,200,"OK",cors,sms_out);
     return;
   }
   if(!strcmp(method,"GET")&&!strcmp(path,"/api/sms/unread")){
     if(at_sms_unread(sms_out,sizeof sms_out))reply(fd,503,"Service Unavailable",cors,sms_out);
     else reply(fd,200,"OK",cors,sms_out);
     return;
   }
   if(!strcmp(method,"POST")&&!strcmp(path,"/api/sms/send")){
     /* 完整 JSON 反转义提取（#6）：转义引号、换行、Unicode 等正确解码 */
     char number[64]="",text[4096]="";
     int nhas=json_field(body,"number",number,sizeof number);
     int thas=json_field(body,"text",text,sizeof text);
     if(nhas<0||thas<0){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid JSON body\"}");return;}
     if(!number[0]||!text[0]){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"number and text required\"}");return;}
     if(outbox_make_room()){reply(fd,507,"Insufficient Storage",cors,"{\"ok\":false,\"error\":\"SMS history is full; pending cloud uploads were kept\"}");return;}
     if(at_sms_send(number,text,sms_out,sizeof sms_out))reply(fd,503,"Service Unavailable",cors,sms_out);
     else {struct timespec now;clock_gettime(CLOCK_REALTIME,&now);long long ts=(long long)now.tv_sec*1000+now.tv_nsec/1000000;char id[64];if(outbox_store(number,text,ts,id,sizeof id))reply(fd,200,"OK",cors,"{\"ok\":true,\"history_saved\":false}");else reply(fd,200,"OK",cors,"{\"ok\":true,\"history_saved\":true}");}
     return;
   }
  if(!strcmp(method,"POST")&&!strcmp(path,"/api/sms/delete")){
    /* P1-4：index 改用 json_field 提取（原手写 strstr 会误定位到正文或
     * 其他字符串里的 "index" 字样）；json_field 已支持整数字面量。 */
    char idxs[16]="";
    int ihas=json_field(body,"index",idxs,sizeof idxs);
    if(ihas<0){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid JSON body\"}");return;}
    if(!idxs[0]||strspn(idxs,"0123456789")!=strlen(idxs)){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"index required\"}");return;}
     /* 身份一致性检查（#17）：调用方可附 addr/text，服务端与设备当前
      * 槽位内容比对，防止页面旧快照或索引复用导致误删。 */
     char addr[64]="",text[4096]="";
     int ahas=json_field(body,"addr",addr,sizeof addr);
     int thas=json_field(body,"text",text,sizeof text);
     if(ahas<0||thas<0){reply(fd,400,"Bad Request",cors,"{\"ok\":false,\"error\":\"invalid JSON body\"}");return;}
     if(at_sms_delete(atoi(idxs),ahas==0?addr:NULL,thas==0?text:NULL,sms_out,sizeof sms_out))reply(fd,503,"Service Unavailable",cors,sms_out);
     else reply(fd,200,"OK",cors,sms_out);
     return;
   }
   reply(fd,404,"Not Found",cors,"{\"ok\":false,\"error\":\"not found\"}");return;
 }

 if(!strcmp(method,"GET")&&!strcmp(path,"/api/auth-check")){reply(fd,200,"OK",cors,"{\"ok\":true}");return;}
 if(!strcmp(method,"GET")&&!strcmp(path,"/api/client-ip")){struct sockaddr_in peer;socklen_t plen=sizeof peer;char ip[INET_ADDRSTRLEN],out[96];if(getpeername(fd,(struct sockaddr*)&peer,&plen)||peer.sin_family!=AF_INET||!inet_ntop(AF_INET,&peer.sin_addr,ip,sizeof ip)){reply(fd,500,"Internal Server Error",cors,"{\"ok\":false,\"error\":\"client address unavailable\"}");return;}snprintf(out,sizeof out,"{\"ip\":\"%s\"}",ip);reply(fd,200,"OK",cors,out);return;}

 reply(fd,404,"Not Found",cors,"{\"ok\":false,\"error\":\"not found\"}");}
int main(int argc,char **argv){
 char tokpath[512],s[128];
 const char *v,*addr="192.168.0.1";
 unsigned long port=8080,sms_port=0;
 int ls[2]={-1,-1},ports[2],count=1,force_sms_only=0;
 if((v=getenv("SS_API_ROOT"))&&*v)base=v;
 (void)argv;
 if(argc!=1)return 2;
 if((v=getenv("SS_API_BIND"))&&*v)addr=v;
 if((v=getenv("SS_API_PORT"))&&*v){char *e;port=strtoul(v,&e,10);if(*e||port<1||port>65535)return 2;}
 if((v=getenv("SS_API_SMS_PORT"))&&*v){char *e;sms_port=strtoul(v,&e,10);if(*e||sms_port>65535)return 2;}
 if((v=getenv("SS_API_UPSTREAM_PORT"))&&*v){char *e;unsigned long u=strtoul(v,&e,10);if(*e||u<1||u>65535)return 2;upstream_port=(unsigned short)u;}
 if((v=getenv("SS_API_SMS_ONLY"))&&*v){if(strcmp(v,"1"))return 2;force_sms_only=1;}
 if(snprintf(tokpath,sizeof tokpath,"%s/api.token",base)>=(int)sizeof tokpath)return 2;
 {int tf=open(tokpath,O_RDONLY|O_NOFOLLOW);struct stat ts;if(tf<0||fstat(tf,&ts)||!S_ISREG(ts.st_mode)||(ts.st_mode&077)||ts.st_uid!=geteuid()){if(tf>=0)close(tf);return 2;}FILE *f=fdopen(tf,"r");if(!f){close(tf);return 2;}if(!fgets(s,sizeof s,f)){fclose(f);return 2;}fclose(f);}
 s[strcspn(s,"\r\n")]=0;
 if(strlen(s)!=64)return 2;
 for(size_t i=0;i<64;i++)if(!isxdigit((unsigned char)s[i]))return 2;
 strcpy(token,s);
 signal(SIGPIPE,SIG_IGN);
 ls[0]=make_listener(addr,port);
 if(ls[0]<0){perror("ss-api");return 2;}
 ports[0]=(int)port;
 if(sms_port&&sms_port!=port){ls[1]=make_listener(addr,sms_port);if(ls[1]<0){perror("ss-api SMS listener");close(ls[0]);return 2;}ports[1]=(int)sms_port;count=2;}
 for(;;){
   struct pollfd pfd[2];
   for(int i=0;i<count;i++){pfd[i].fd=ls[i];pfd[i].events=POLLIN;pfd[i].revents=0;}
   int ready=poll(pfd,(nfds_t)count,-1);
   if(ready<0){if(errno==EINTR)continue;break;}
   for(int i=0;i<count;i++)if(pfd[i].revents&POLLIN){
     int c=accept(ls[i],0,0);
     if(c<0){if(errno==EINTR)continue;continue;}
     if(fcntl(c,F_SETFD,FD_CLOEXEC)<0){close(c);continue;}
     if(snprintf(authority,sizeof authority,"%s:%d",addr,ports[i])>=(int)sizeof authority){close(c);continue;}
     snprintf(runtime_origin,sizeof runtime_origin,"http://%s",authority);origin=runtime_origin;
     sms_only=force_sms_only||(sms_port&&ports[i]==(int)sms_port);
     handle(c);
     close(c);
   }
 }
 for(int i=0;i<count;i++)if(ls[i]>=0)close(ls[i]);
 return 1;
}
