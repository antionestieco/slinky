#include <cassert>
#include <cstdio>
#include "slinky/bed_defense.h"
struct Bed { int x=0,y=64,z=0,fx=0,fz=1;unsigned short icons[64];int count=0,status=0; };
int main(){
    Bed b;
    auto bare=[](int x,int y,int z)->unsigned{return x==0&&y==64&&(z==0||z==1)?26<<4:0;};
    tweaker_defense::scan(b,4,bare);assert(b.status==1&&b.count==0);
    auto wool=[](int,int,int)->unsigned{return 35<<4|14;};
    tweaker_defense::scan(b,4,wool);assert(b.status==0&&b.count==1&&b.icons[0]==(35<<4|14));
    auto exposed=[](int x,int y,int z)->unsigned{return x==-1&&y==64&&z==0?0:35<<4|14;};
    tweaker_defense::scan(b,3,exposed);assert(b.status==2&&b.count==1);
    auto gapped=[](int x,int y,int z)->unsigned {return x>1||x<-1||z>2||z<-1||y>65?49<<4:0;};
    tweaker_defense::scan(b,4,gapped);assert(b.status==1&&b.count==0);
    auto layered=[](int x,int y,int z)->unsigned {return x>=-1&&x<=1&&z>=-1&&z<=2&&y<=65?35<<4:49<<4;};
    tweaker_defense::scan(b,3,layered);assert(b.count==2&&b.icons[0]==35<<4&&b.icons[1]==49<<4);
    assert(tweaker_defense::icon((17<<4)|8)==(17<<4));
    assert(tweaker_defense::icon((17<<4)|9)==((17<<4)|1));
    assert(tweaker_defense::icon((35<<4)|14)==((35<<4)|14));
    for(int i=0;i<4;i++){const int dx[]={0,-1,0,1},dz[]={1,0,-1,0};b.fx=dx[i];b.fz=dz[i];tweaker_defense::scan(b,4,wool);assert(b.count==1&&b.status==0);}
    tweaker_defense::scan(b,100,[](int x,int y,int z)->unsigned{assert(x>=-5&&x<=5&&z>=-5&&z<=5&&y<=68);return 35<<4;});
    puts("Bed defense checks passed: bare, protected, exposed, gapped layers, material order, metadata, orientation, bounds.");
}
