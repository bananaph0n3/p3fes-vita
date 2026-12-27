// Host test of the test menu. ps2_host_backend.h is a stand-in with Color, DrawRectangle and a DrawText that fills g_drawn:
//   g++ -std=c++20 -fsanitize=address,undefined -I<stand-in> -Ips2xRuntime/include -Ips2xRuntime/src/lib/game_overrides
//       -Ip3fes/native_renderer <this file> ps2xRuntime/src/lib/game_overrides/p3fes_test_menu.cpp
#include "p3fes_test_menu.h"
#include "p3fes_test_menu.h"
#include "runtime/ps2_pad.h"
#include "overlay.h"
#include "ps2_host_backend.h"
#include <cassert>
#include <cstdio>
std::vector<std::string> g_drawn;
std::atomic<Ps2PadFilter> g_ps2PadFilter{nullptr};
using namespace p3fes_test_menu;
uint64_t t = 0;
constexpr uint16_t U=0x10,D=0x40,L=0x80,R=0x20,X=0x4000,O=0x2000,L1=0x400,R1=0x800,S=1;
bool tap(uint16_t b){ t+=30; bool a=input(b,t); t+=30; input(0,t); return a; }
void open(){ t+=30; assert(!input(L1,t)); assert(!input(L1|R1,t)); assert(input(L1|R1|S,t)); assert(input(L1|R1,t)); assert(input(0,t)); }
std::string rows(){ g_drawn.clear(); draw(960,544); std::string s; for(auto&x:g_drawn) s+=x+"\n"; return s; }
std::vector<std::string> run(GameState s,int frames){ std::vector<std::string> out; std::string l; for(int i=0;i<frames;++i) if(update(s,l)) out.push_back(l); return out; }
int main(){
  enable(); GameState place; place.scene=true; GameState fight; fight.fight=true; GameState black;
  assert(!input(0,0)); assert(!tap(X)); assert(rows().empty());
  run(place,100);
  open(); puts(rows().c_str()); assert(tap(X)); auto q=run(place,5); assert(q.size()==2&&q[0]=="hp 999\nsp 999\nfoehp 1\n"); printf("%s",q[1].c_str());
  // in a fight: the second half waits
  tap(X); q=run(fight,300); assert(q.size()==1); assert(rows().find("waits until")!=std::string::npos); q=run(place,59); assert(q.empty()); q=run(place,2); assert(q.size()==1);
  // fights page: Hermit from a place
  tap(D); tap(X); puts(rows().c_str()); for(int i=0;i<5;++i) tap(D); t+=30; assert(input(X,t)); assert(rows().empty());
  assert(input(X,t+=30)); assert(input(X|U,t+=30)); assert(input(0,t+=30)==false); assert(!input(U,t+=30)); input(0,t+=30);
  q=run(place,3); assert(q.size()==1&&q[0]=="battle 421\n");
  // restart from the fight: lounge at once, then wait for it
  run(fight,1); open(); for(int i=0;i<7;++i) tap(D); tap(X); q=run(fight,2); assert(q.size()==1&&q[0]=="now\nfield 7,2\n");
  q=run(place,59); assert(q.empty()); q=run(fight,10); assert(q.empty()); q=run(place,60); assert(q.size()==1&&q[0]=="battle 421\n");
  // number with ten steps, wrap
  open(); tap(U);tap(U); tap(R1); tap(R); tap(D); assert(rows().find("< 427 >")!=std::string::npos); tap(X); q=run(place,130); assert(q[0]=="battle 427\n");
  // black screen: leave at once, chosen inside the fights page (last row)
  run(black,1); open(); tap(D);tap(D); tap(X); q=run(black,1); assert(q.size()==1&&q[0]=="now\nfield 7,2\n");
  // party names skip the navigator, switch
  open(); tap(O); tap(D);tap(D); tap(X); tap(D);tap(D); tap(R); tap(R); puts(rows().c_str()); assert(rows().find("Member 3:  < Shinjiro >")!=std::string::npos);
  tap(D); tap(X); run(place,130); 
  tap(O); tap(D);tap(D);tap(D); GameState on=place; on.hp=true; run(on,1); assert(rows().find("Keep HP full: ON")!=std::string::npos); tap(X); q=run(on,1); assert(q[0]=="hp 0\n");
  // held key repeats, closing with the buttons
  t+=1000; input(D,t); for(int i=0;i<100;++i){ input(D,t+=10);} input(0,t+=10); puts(rows().c_str());
  input(L1|R1|S,t+=30); assert(rows().empty()); assert(input(S,t+=30)); assert(!input(0,t+=30)); assert(!input(S,t+=30));
  // every page draws, every entry can be chosen
  for(int p=0;p<14;++p) for(int e=0;e<16;++e){ input(0,t+=30); while(!rows().empty()) tap(O); open(); while(rows().find("Test menu")==std::string::npos) tap(O); for(int i=0;i<p;++i)tap(D); tap(X); if(rows().empty()) continue; for(int i=0;i<e;++i)tap(D); tap(L);tap(R);tap(X); for(auto&r:run(place,500)) assert(r.find('$')==std::string::npos); }
  // lists: steps, groups of ten, the entry after it, a broken line is left out
  setList(SceneList,"104,1\t43\tFirst words\r\n105,1\t2\tSecond\nbroken\n111,2\t-\tThird\n120,1\t3\tFourth\n");
  while(!rows().empty()) tap(O);
  run(place,300);
  for(int p=0;p<14&&rows().find("Play this scene")==std::string::npos;++p){ while(!rows().empty()) tap(O); open(); while(rows().find("Test menu")==std::string::npos) tap(O); for(int i=0;i<p;++i) tap(D); tap(X); }
  for(int i=0;i<4&&rows().find("< 104,1  First words >")==std::string::npos;++i){ tap(D); tap(R); }
  assert(rows().find("< 105,1  Second >")!=std::string::npos||rows().find("< 104,1  First words >")!=std::string::npos);
  while(rows().find("< 104,1")==std::string::npos) tap(L);
  tap(R1); assert(rows().find("< 111,2  Third >")!=std::string::npos); tap(R1); assert(rows().find("< 120,1")!=std::string::npos); tap(L1); assert(rows().find("< 111,2")!=std::string::npos);
  tap(L); assert(rows().find("< 105,1")!=std::string::npos); tap(D);tap(D); tap(X); q=run(place,130); assert(q.size()==1&&q[0]=="scene 111,2\n");
  open(); while(rows().find("Play this scene")==std::string::npos){ tap(O); if(rows().empty()) open(); tap(X);} tap(U);tap(U); while(rows().find("< 105,1")==std::string::npos) tap(L); tap(D); tap(X); q=run(place,130); assert(q.size()==1&&q[0]=="time 2\nscene 105,1\n");
  puts("ok"); }
