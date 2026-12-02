#pragma once
// Fixed-capacity UTF-8 editor. Positions are always codepoint boundaries.
struct SearchEditor {
 char text[101]; unsigned cursor,anchor;
 unsigned size()const{unsigned n=0;while(text[n])++n;return n;}
 unsigned left(unsigned p)const{if(p){--p;while(p&&((unsigned char)text[p]&192)==128)--p;}return p;}
 unsigned right(unsigned p)const{unsigned n=size();if(p<n){++p;while(p<n&&((unsigned char)text[p]&192)==128)++p;}return p;}
 bool word(unsigned p)const{unsigned char c=text[p];return c>=128||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_';}
 unsigned wordLeft(unsigned p)const{while(p&&!word(left(p)))p=left(p);while(p&&word(left(p)))p=left(p);return p;}
 unsigned wordRight(unsigned p)const{unsigned n=size();while(p<n&&word(p))p=right(p);while(p<n&&!word(p))p=right(p);return p;}
 unsigned begin()const{return cursor<anchor?cursor:anchor;}
 unsigned end()const{return cursor>anchor?cursor:anchor;}
 void selectAll(){anchor=0;cursor=size();}
 void move(unsigned p,bool shift){cursor=p;if(!shift)anchor=p;}
 void erase(){unsigned a=begin(),b=end(),n=size();for(unsigned i=b;i<=n;++i)text[a+i-b]=text[i];cursor=anchor=a;}
 void clear(){text[0]=0;cursor=anchor=0;}
 void insert(const char *s){unsigned n=size(),a=begin(),b=end(),count=0,capacity=100-(n-(b-a));while(s[count]&&(unsigned char)s[count]>=32&&count<capacity)++count;if(s[count])while(count&&((unsigned char)s[count]&192)==128)--count;if(!count)return;erase();n=size();for(unsigned i=n+1;i>cursor;--i)text[i+count-1]=text[i-1];for(unsigned i=0;i<count;++i)text[cursor+i]=s[i];cursor+=count;anchor=cursor;}
 void key(int k,bool ctrl,bool shift){if(ctrl&&k==26){selectAll();return;}unsigned p=cursor;if(k==0x3f)p=ctrl?wordLeft(p):(!shift&&cursor!=anchor?begin():left(p));else if(k==0x41)p=ctrl?wordRight(p):(!shift&&cursor!=anchor?end():right(p));else if(k==0x5c)p=0;else if(k==0x5b)p=size();else if(k==0x53||k==0x5f){if(cursor==anchor)anchor=k==0x53?(ctrl?wordLeft(p):left(p)):(ctrl?wordRight(p):right(p));erase();return;}else return;move(p,shift);}
};
