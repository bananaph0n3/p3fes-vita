#include "native_renderer/screen_batch.h"
#include <cstdio>
#include <map>
#include <random>
#include <set>
using namespace p3fes::native_renderer;
int main(){ std::mt19937 r(3); detail::AtlasAllocator a; uint64_t frame=0; struct L{detail::AtlasSlot s;}; std::vector<L> live; 
 std::map<std::array<int,3>,uint64_t> freed; long given=0,none=0;
 // cells in use now or released < 5 frames ago must never be given out, and no two live slots may overlap
 for(int step=0;step<300000;++step){ if(r()%12==0)++frame; if(live.size()<200&&r()%2){int w=(r()%4)?28:8+r()%57,h=(r()%4)?28:8+r()%57; auto s=a.allocate(w,h,frame); if(!s.valid()){++none;continue;} ++given;
   auto it=freed.find({s.page,s.x,s.y}); if(it!=freed.end()&&it->second+5>frame){puts("REUSED TOO SOON");return 1;}
   for(auto&o:live) if(o.s.page==s.page&&s.x-1<o.s.x+o.s.w+1&&o.s.x-1<s.x+s.w+1&&s.y-1<o.s.y+o.s.h+1&&o.s.y-1<s.y+s.h+1){puts("OVERLAP");return 1;}
   if(s.x<1||s.y<1||s.x+s.w+1>512||s.y+s.h+1>512){puts("OUTSIDE");return 1;} live.push_back({s});}
  else if(!live.empty()){size_t i=r()%live.size(); auto s=live[i].s; a.release(s,frame); freed[{s.page,s.x,s.y}]=frame; live[i]=live.back(); live.pop_back();}}
 // without frame numbers: as before, free at once
 detail::AtlasAllocator b; auto s=b.allocate(28,28); b.release(s); auto t=b.allocate(28,28); if(t.x!=s.x||t.y!=s.y||t.page!=s.page){puts("NO REUSE");return 1;}
 printf("ok: %ld slots given, %ld refused, pages %d\n",given,none,a.pageCount()); }
