// 正常路徑走不到的終點（沒有裝置、放棄、不支援……）：一串 event 之後要停在指定的 state
#include <zeton/scxml/chart.h>
#include <zeton/scxml/arena.h>
#include <fstream>
#include <sstream>
#include <vector>
#include <new>
#include <string>
#include <cstdio>
using namespace zeton::scxml;using std::string;
int main(int,char**v){struct T{const char*c;std::vector<const char*>e;const char*want;};int bad=0;
for(T t:{T{"z-blkd",{"error.absent"},"absent"},{"z-session",{"term.none"},"absent"},{"z-session",{"term.ready","line.ready","command.risky","timeout"},"prompt"},{"z-session",{"term.ready","line.ready","done","job.started","key.cancel","timeout","done"},"prompt"},{"z-session",{"term.ready","line.ready","done","term.gone"},"offline"},{"z-blkd",{"error.device","limit"},"broken"},{"z-inputd",{"error.absent"},"absent"},{"z-inputd",{"done","device.error","error.stop"},"broken"},{"z-nicd",{"error.absent"},"absent"},{"z-nicd",{"error.device","limit"},"broken"},{"z-usbd",{"error.absent"},"absent"},{"z-usbd",{"error.firmware"},"broken"},{"z-usbd",{"done","error.device","limit"},"broken"},{"z-usbblkd",{"storage.found","error.size"},"rejected"},{"z-usbblkd",{"storage.found","timeout","storage.gone"},"waiting"},{"z-disk",{"disk.ready","error.table"},"unusable"},{"z-disk",{"disk.ready","error.table","peer.down.z-blkd"},"waiting"},{"z-volume",{"volume.found","error.format"},"rejected"},{"z-volume",{"volume.found","done","cmd.umount","error.write"},"mounted"},{"z-volume",{"volume.found","done","cmd.umount","done","cmd.mount","done"},"mounted"},{"z-tlsd",{"error.random"},"refusing"},{"z-tlsd",{"done","net.up","drain","drain.cancel","net.up"},"serving"},{"z-tlsd",{"done","net.up","drain","connections.none"},"end"},{"z-gfx",{"screen.none"},"headless"},{"z-gfx",{"screen.yours","display.found","driver.ready"},"native"},{"z-gfx",{"screen.yours","display.found","driver.ready","driver.lost"},"framebuffer"},{"z-gfx",{"screen.yours","display.found","timeout"},"framebuffer"},{"trap",{"syscall","fast","timer","done","done","fault","done","done"},"user"},{"trap",{"fault","error.kernel"},"panic"},{"z-devd",{"error.table","error.pci","done"},"idle"}}){
 std::ifstream f(string(v[1])+"/"+t.c+".scxml");std::stringstream b;b<<f.rdbuf();string s=b.str();static uint8_t m[1<<18];__builtin_memset(m,0,sizeof m);Arena a(m,sizeof m);alignas(16) static char cm[sizeof(Chart)];__builtin_memset(cm,0,sizeof cm);Chart&c=*new(cm)Chart();Hooks h;string last;h.ctx=&last;h.on_enter=[](void*x,int,const char*i){*(string*)x=i;};const char*e=nullptr;
 if(!c.load(s.data(),s.size(),a,0,h,&e)){printf("LOAD %s %s\n",t.c,e);return 1;}c.start();for(auto x:t.e)c.send(x);if(last!=t.want&&!c.is(t.want)){printf("錯 %s 要 %s 得 %s\n",t.c,t.want,last.c_str());bad++;}}
printf("終點 30 種，錯 %d\n",bad);return bad;}
