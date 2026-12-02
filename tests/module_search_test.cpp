#include "slinky/module_search.h"
int main() {
    if(!module_search_contains("Aim Assist","aIm")) return 1;
    if(!module_search_contains("Search every description","DESCRIPTION")) return 2;
    if(module_search_contains("Aim","Aim Assist")) return 3;
    if(module_search_contains("Aim Assist","xyz")) return 4;
    if(!module_search_contains(nullptr,"")) return 5;
    if(module_search_contains(nullptr,"test")) return 6;
    if(!module_search_contains("Auto Tool","tool")) return 7;
    return 0;
}
