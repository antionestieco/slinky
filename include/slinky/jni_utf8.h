#pragma once
#include "slinky/jcall.h"
// Standard UTF-8 at the native UI/path boundary; JNI's modified UTF-8 is different for supplementary characters.
extern "C" jstring slinky_java_utf8(JNIEnv *,const char *);
extern "C" char *slinky_utf8_java(JNIEnv *,jstring); // libc_free by caller
