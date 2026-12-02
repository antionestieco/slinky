#include <cassert>
#include <cstring>
#include "slinky/windows_text_input.h"
int main(){unsigned short pending=0;char text[4]={};assert(slinky_windows_text(&pending,'A',text)==1&&text[0]=='A');assert(slinky_windows_text(&pending,0xe9,text)==2&&(unsigned char)text[0]==0xc3&&(unsigned char)text[1]==0xa9);assert(slinky_windows_text(&pending,0xd83d,text)==-1);assert(slinky_windows_text(&pending,0xde00,text)==4&&!std::memcmp(text,"\xf0\x9f\x98\x80",4));assert(!pending);assert(slinky_windows_text(&pending,0xde00,text)==0);assert(slinky_windows_text(&pending,0xd83d,text)==-1);assert(slinky_windows_text(&pending,'B',text)==1&&text[0]=='B'&&!pending);}
