// 把 docs/charts 的圖放在一起跑：隨機弄死服務、弄壞裝置、拔插隨身碟，最後每一支都要回到正常（或說得出原因的終點）
// 驗的是圖的走向，不是程式。good＝環境正常時每個 state 會收到什麼；noise＝隨機的壞事；okst＝算正常的 state
#include <zeton/scxml/chart.h>
#include <zeton/scxml/arena.h>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <deque>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <random>
#include <memory>
#include <algorithm>
using namespace zeton::scxml; using std::string;

struct Svc{string name,chart,host,peer,src;std::unique_ptr<char[]> mem;std::unique_ptr<Arena> ar;Chart*c=nullptr;std::deque<string> keep;};
std::vector<Svc*> S; std::map<string,Svc*> by; std::set<string> hosts;
struct M{Svc*to;string ev;}; std::deque<M> bus; std::map<string,int> lost,qfull;
void deliver(const string&from,const string&to,const string&ev){ bool sub=false; for(auto*s:S)if(s->host==to&&s->name!=to&&s->peer==from){bus.push_back({s,ev});sub=true;} if(!sub||ev.rfind("peer.",0)==0)bus.push_back({by[to],ev}); }
void send(void*ctx,int,const char*e,const char*t){Svc*s=(Svc*)ctx;string n=t+1; if(n=="_parent"){bus.push_back({by[s->host],e});return;} if(n=="_peer")n=s->peer; if(!hosts.count(n)){lost[s->name+" -> "+n]++;return;} deliver(s->host,n,e);}
void tr(void*ctx,int,Trace t,uint16_t,uint16_t,const char*x){ if(t==Trace::Error){qfull[((Svc*)ctx)->name+": "+(x?x:"")]++;} }
int half=0;
void ent(void*ctx,int,const char*st){Svc*s=(Svc*)ctx; if(string(st)=="enumerating")half=0; if(s->chart=="z-disk"&&string(st)=="serving")bus.push_back({by["z-volume@"+s->peer],"volume.found"});}
void ext(void*ctx,int,const char*st){Svc*s=(Svc*)ctx; if(s->chart=="z-disk"&&string(st)=="serving")bus.push_back({by["z-volume@"+s->peer],"volume.gone"});}
void boot1(Svc*s){ s->mem.reset(new char[1<<18]()); s->ar.reset(new Arena((uint8_t*)s->mem.get(),1<<18)); s->c=new(s->ar->alloc(sizeof(Chart),16))Chart(); Hooks h; h.ctx=s;h.send=send;h.trace=tr;h.on_enter=ent;h.on_exit=ext; const char*err=nullptr;
 if(!s->c->load(s->src.data(),s->src.size(),*s->ar,0,h,&err)){printf("LOAD %s: %s\n",s->name.c_str(),err?err:"?");exit(1);} s->c->start();}
void boot(const string&h){for(auto*s:S)if(s->host==h)boot1(s);}
string conf(Svc*s){string r;for(int i=0;i<s->c->state_count();++i)if(s->c->state_id(i)&&s->c->is(s->c->state_id(i)))r+=string(r.empty()?"":".")+s->c->state_id(i);return r;}
bool isst(const string&chart,const char*st){for(auto*s:S)if(s->chart==chart&&s->c->is(st))return true;return false;}
void fire(Svc*s,const string&e){ if(!s->c->running())return; s->keep.push_back(e); if(s->keep.size()>200)s->keep.pop_front(); s->c->send(s->keep.back().c_str());
  if(e=="volume.lost"&&s->name=="z-fsd"&&!isst("z-volume","mounted")){s->keep.push_back("volumes.none");s->c->send(s->keep.back().c_str());}
  if(e=="terminal.lost"&&s->name=="z-shell"&&!isst("z-session","online")){s->keep.push_back("terminals.none");s->c->send(s->keep.back().c_str());}
  if(e=="address.lost"&&s->name=="z-netd"&&!isst("z-link","up")){s->keep.push_back("addresses.none");s->c->send(s->keep.back().c_str());} }
void drain(){int g=0;while(!bus.empty()&&g++<5000){auto m=bus.front();bus.pop_front();fire(m.to,m.ev);} if(g>=5000){printf("!! 訊息停不下來\n");exit(2);} }
void crash(const string&h){ for(auto i=bus.begin();i!=bus.end();)i=i->to->host==h?bus.erase(i):i+1; for(auto&o:hosts)if(o!=h)deliver(h,o,"peer.down."+h); boot(h); for(auto&o:hosts)if(o!=h){deliver(h,o,"peer.up."+h);deliver(o,h,"peer.up."+o);} drain(); }
// 正常路徑：環境在這個 state 會送什麼
std::map<string,std::map<string,string>> good={
 {"z-devd",{{"tables","done"},{"pci","done"},{"reporting","done"}}},
 {"z-blkd",{{"setup","done"},{"resetting","done"}}},{"z-inputd",{{"setup","done"},{"resetting","done"}}},
 {"z-nicd",{{"setup","done"},{"resetting","done"},{"unplugged","wire.up"}}},
 {"z-disk",{{"scanning","done"}}},{"z-volume",{{"checking","done"},{"unmounting","done"},{"unmounted","cmd.mount"}}},
 {"z-link",{{"discover","dhcp.offer"},{"request","dhcp.ack"},{"renewing","dhcp.ack"}}},
 {"z-gfx",{{"claiming","done"},{"probing","timeout"}}},
 {"z-session",{{"offline","timeout"},{"parsing","done"},{"confirming","timeout"},{"running","done"},{"working","job.done"},{"cancelling","job.failed"},{"printing","done"}}},
 {"z-tensor-pool",{{"restoring","done"},{"reclaiming","done"},{"rebuilding","done"}}},
 {"z-debugd",{{"attach","console.ok"},{"gdb","gdb.detach"},{"flushing","done"}}},
 {"z-usbd",{{"taking","done"},{"setup","done"},{"resetting","done"},{"enumerating","scan.finished"}}},
 {"z-usbblkd",{{"identifying","reply.ready"}}},
 {"z-tlsd",{{"preparing","done"},{"draining","drain.cancel"}}}};
std::map<string,std::set<string>> okst={{"z-devd",{"idle"}},{"z-blkd",{"ready"}},{"z-inputd",{"ready"}},{"z-nicd",{"linked"}},{"z-fsd",{"serving"}},{"z-disk",{"serving"}},{"z-volume",{"mounted"}},{"z-netd",{"online"}},{"z-link",{"up"}},{"z-gfx",{"framebuffer","native"}},{"z-shell",{"serving"}},{"z-session",{"prompt"}},{"z-tensor-pool",{"serving"}},{"z-debugd",{"text"}},{"z-usbd",{"ready"}},{"z-usbblkd",{"ready"}},{"z-tlsd",{"serving"}}};
// 環境隨機事件（不致命的）
std::map<string,std::vector<string>> noise={{"z-blkd",{"device.error"}},{"z-inputd",{"device.error"}},{"z-nicd",{"device.error","wire.down","wire.up"}},{"z-link",{"timeout","dhcp.nak","lease.renew","lease.expired"}},{"z-usbd",{"device.error","port.change"}},{"z-usbblkd",{"UNPLUG"}},{"z-tlsd",{"drain","drain.cancel"}},{"z-session",{"line.ready","command.risky","answer.yes","job.started","key.cancel","error.unknown"}},{"z-gfx",{"display.found","driver.ready","driver.lost"}},{"z-debugd",{"cmd.gdb","gdb.continue","target.stopped","gdb.detach"}},{"z-volume",{"cmd.umount","timeout"}},{"z-tensor-pool",{"error.ledger"}},{"z-devd",{"cmd.rescan"}}};
#ifndef NOTIFY
#define NOTIFY 1
#endif
bool plugged=true;
void goodstep(){ for(auto*s:S){ auto&g=good[s->chart]; for(auto&[st,e]:g) if(s->c->is(st.c_str())){ 
   // z-usbd 掃完時：把插著的隨身碟告訴 z-usbblkd（動作的事）
   if(s->name=="z-usbd"&&st=="enumerating"){ if(!half){half=1;deliver("z-usbd","z-usbblkd",plugged?"storage.found":"storage.gone");drain();break;} half=0; }
   fire(s,e); drain(); break; } } }
int main(int n,char**v){ string d=v[1]; auto add=[&](string name,string chart,string host,string peer){auto*s=new Svc;std::ifstream f(d+"/"+chart+".scxml");std::stringstream b;b<<f.rdbuf();s->src=b.str();s->name=name;s->chart=chart;s->host=host;s->peer=peer;S.push_back(s);by[name]=s;hosts.insert(host);};
 for(string c:{"z-devd","z-blkd","z-inputd","z-nicd","z-fsd","z-netd","z-shell","z-tensor-pool","z-usbd","z-usbblkd","z-tlsd"})add(c,c,c,"");
 add("z-nicd.1","z-nicd","z-nicd.1","");
 for(string p:{"z-blkd","z-usbblkd"}){add("z-volume@"+p,"z-volume","z-fsd","");add("z-disk@"+p,"z-disk","z-fsd",p);}
 for(string p:{"z-nicd","z-nicd.1"})add("z-link@"+p,"z-link","z-netd",p);
 add("z-session@z-inputd","z-session","z-shell","z-inputd");
 std::mt19937 r(7); int bad=0; std::map<string,int> stuck; std::map<string,string> ex; std::map<string,std::set<string>> seen;
 for(int round=0;round<3000;++round){ bus.clear(); std::shuffle(S.begin(),S.end(),r); std::vector<string> log; plugged=true;
  for(auto&h:hosts)boot(h); for(auto&s:hosts)for(auto&o:hosts)if(o!=s)deliver(o,s,"peer.up."+o); drain();
  int k=r()%40; for(int i=0;i<k;++i){ int w=r()%10; Svc*s=S[r()%S.size()];
    if(w<4){goodstep();log.push_back("(正常走一步)");}
    else if(w<6){crash(s->host);log.push_back("當掉 "+s->host);}
    else {auto&q=noise[s->chart]; if(q.empty())continue; string e=q[r()%q.size()]; if(e=="UNPLUG"){plugged=!plugged; fire(by["z-usbd"],"port.change"); log.push_back(plugged?"插上隨身碟":"拔掉隨身碟");} else {log.push_back(s->name+" 收到 "+e+" @"+conf(s)); fire(s,e);} drain();}
    for(auto*o:S)seen[o->name].insert(conf(o)); }
  if(!plugged&&r()%2){plugged=true;fire(by["z-usbd"],"port.change");drain();}
  for(int i=0;i<30;++i){goodstep();for(auto*o:S)seen[o->name].insert(conf(o));}
  for(auto*s:S){bool ok=false;for(auto&o:okst[s->chart])ok|=s->c->is(o.c_str()); if(!plugged){if(s->name=="z-usbblkd"||s->name=="z-disk@z-usbblkd")ok=s->c->is("waiting"); if(s->name=="z-volume@z-usbblkd")ok=s->c->is("absent");} if(s->name=="z-tensor-pool")ok|=s->c->is("broken"); if(!ok&&s->c->running()){string key=s->name+" 卡在 "+conf(s); if(!stuck[key]++||log.size()<ex[key+"#"].size()){string l;for(auto&x:log)l+="    "+x+"\n";ex[key]=l;ex[key+"#"]=string(log.size(),'x');}bad++;}}
 }
 int un=0;for(auto*s:S)for(int i=0;i<s->c->state_count();++i){const char*id=s->c->state_id(i);if(!id)continue;bool f=false;for(auto&c:seen[s->name])f|=("."+c+".").find("."+string(id)+".")!=string::npos;if(!f){printf("沒走到：%s.%s\n",s->name.c_str(),id);un++;}}
 printf("3000 輪，沒回到正常：%d\n",bad); for(auto&[k,c]:stuck)printf("- %s：%d 次，最短例子：\n%s",k.c_str(),c,ex[k].c_str());
 for(auto&[k,c]:qfull)printf("trace 錯誤 %s：%d\n",k.c_str(),c); for(auto&[k,c]:lost)printf("%s：%d\n",k.c_str(),c); return bad!=0;}
