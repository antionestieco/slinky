#pragma once
// Calamus gen2 (Ornithe / OneClient 1.8.9) name mapping: src/engine/jni/calamus.cpp, built into slinky.dll (its tables,
// src/engine/jni/calamus/*.inc, are generated data: the Calamus 1.8.9 mappings joined with the MCP SRG/MCP names; check
// them against slinky.dll's lookups with tools/verify_calamus_coverage.py). calamus_probe (init_jni_ids)
// switches it on only when the game's Minecraft class has the Calamus names (m_20213497 / f_10347709 == "1.8.9"); on every
// other client calamus_active() stays false, every `if (calamus_active())` path is skipped and the game's own names are
// used exactly as before.
#include "slinky/jnienv.h"
extern "C" bool calamus_active();
extern "C" bool calamus_probe(JNIEnv *,jobject,jmethodID);
extern "C" const char *calamus_class(const char *);
extern "C" const char *calamus_notch(const char *);
extern "C" const char *calamus_member(const char *,const char *,const char *,bool field);
extern "C" bool calamus_descriptor(const char *,char *,unsigned);
extern "C" void *calamus_jni_member(const JNINativeInterface_ *,JNIEnv *,jclass,const char *,const char *,bool field,bool is_static);

extern "C" void calamus_remap_hook(JNIEnv *,void *);
