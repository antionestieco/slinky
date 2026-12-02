#pragma once
inline bool module_search_contains(const char *text, const char *q) {
    if (!q || !*q) return true;
    if (!text) return false;
    for (; *text; ++text) {
        unsigned i=0;
        while(q[i] && text[i]) {
            char a=text[i], b=q[i];
            if(a>='A' && a<='Z') a+=32;
            if(b>='A' && b<='Z') b+=32;
            if(a!=b) break;
            ++i;
        }
        if(!q[i]) return true;
    }
    return false;
}
