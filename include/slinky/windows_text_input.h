#pragma once
#include "slinky/win32.h"
// Returns -1 for a buffered high surrogate, 0 for invalid input, or the UTF-8 byte count.
inline int slinky_windows_text(unsigned short *pending,unsigned unit,char output[4]){wchar_t wc=(wchar_t)unit,units[2]={wc,0};int count=1;if(wc>=0xd800&&wc<=0xdbff){*pending=(unsigned short)wc;return -1;}if(wc>=0xdc00&&wc<=0xdfff&&*pending){units[0]=(wchar_t)*pending;units[1]=wc;count=2;}*pending=0;return WideCharToMultiByte(65001,0x80,units,count,output,4,nullptr,nullptr);}
