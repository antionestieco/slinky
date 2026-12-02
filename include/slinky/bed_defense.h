// Defense rings and material normalization ported from SlinkyTweaker scan.rs.
#pragma once
namespace tweaker_defense {
static unsigned icon(unsigned v){unsigned id=v>>4,meta=v&15;switch(id){case 1:case 5:case 24:case 35:case 95:case 98:case 159:case 160:case 171:break;case 17:case 162:meta&=3;break;default:meta=0;}return id<<4|meta;}
static bool solid(unsigned v){int id=v>>4;return id!=0&&id!=8&&id!=9&&id!=10&&id!=11&&id!=26&&id!=51;}
template<class Bed,class Read> static void scan(Bed &b,int layers,Read read){
    if(layers<1)layers=1;if(layers>4)layers=4;
    unsigned short keys[4][128]={};unsigned counts[4][128]={};int sizes[4]={};
    int dxfoot=b.fx-b.x,dzfoot=b.fz-b.z;
    for(int n=1;n<=layers;n++){
        int x0=-n+(dxfoot<0?dxfoot:0),x1=n+(dxfoot>0?dxfoot:0),z0=-n+(dzfoot<0?dzfoot:0),z1=n+(dzfoot>0?dzfoot:0);
        for(int dy=0;dy<=n;dy++)for(int dx=x0;dx<=x1;dx++)for(int dz=z0;dz<=z1;dz++){
            if(dx!=x0&&dx!=x1&&dz!=z0&&dz!=z1&&dy!=n)continue;
            double r0=__builtin_sqrt((double)(dx*dx+dz*dz))+dy,r1=__builtin_sqrt((double)((dx-dxfoot)*(dx-dxfoot)+(dz-dzfoot)*(dz-dzfoot)))+dy;
            int ring=(r0>n&&r1>n)?n+1:n;if(ring>layers)continue;--ring;
            unsigned v=read(b.x+dx,b.y+dy,b.z+dz),key=solid(v)?icon(v):0;
            int i=0;for(;i<sizes[ring]&&keys[ring][i]!=key;i++){}if(i==sizes[ring]&&i<128)keys[ring][sizes[ring]++]=(unsigned short)key;
            if(i<128)counts[ring][i]++;
        }
    }
    unsigned open=0,filled=0;for(int i=0;i<sizes[0];i++)if(keys[0][i])filled+=counts[0][i];else open+=counts[0][i];
    b.status=filled==0?1:open?2:0;b.count=0;
    for(int n=0;n<layers;n++){bool any=false;for(int i=0;i<sizes[n];i++){unsigned key=keys[n][i];if(!key)continue;any=true;int k=0;for(;k<b.count&&b.icons[k]!=key;k++){}if(k==b.count&&k<64)b.icons[b.count++]=(unsigned short)key;}if(!any)break;}

}
}
