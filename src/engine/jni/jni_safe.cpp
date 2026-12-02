// Null-safe JNI function table.
// The module code reads fields and calls methods on the player, world, items, ... without checking for null. A
// null object reaches the JVM's fast field accessors (jni_fast_Get*Field) or its call path and kills the game
// with an access violation: a module enabled from the saved profile while still in the menu (no player yet), an
// entity that left the world, a field/method ID the mapping could not resolve.
// Every JNI call of the client goes through slinky_jni(env) (jcall.h and the direct calls), which returns a copy of
// the JVM's table where the calls that dereference an object or ID return 0 / nothing when that handle is null.
// The JVM's own table is not modified.
#include "slinky/jnienv.h"
#include "slinky/jni_safe.h"
#include "slinky/calamus.h"

// One copy per JVM table seen. OneClient's game thread hands out a different table than the thread that first built
// the copy, and that thread then got the raw table: no Calamus name mapping, so module lookups missed (Head Hitter
// "Block.isReplaceable missing"). Each wrapper calls through the calling thread's own table (*env).
static JNINativeInterface_ g_safes[8];
static const JNINativeInterface_ *volatile g_origs[8];   // table each copy was built from
static volatile unsigned g_count;
#define O (*env)

static jfieldID safe_GetFieldID(JNIEnv *env,jclass c,const char *n,const char *d){return calamus_active()?(jfieldID)calamus_jni_member(O,env,c,n,d,true,false):c?O->GetFieldID(env,c,n,d):nullptr;}
static jfieldID safe_GetStaticFieldID(JNIEnv *env,jclass c,const char *n,const char *d){return calamus_active()?(jfieldID)calamus_jni_member(O,env,c,n,d,true,true):c?O->GetStaticFieldID(env,c,n,d):nullptr;}
static jmethodID safe_GetMethodID(JNIEnv *env,jclass c,const char *n,const char *d){return calamus_active()?(jmethodID)calamus_jni_member(O,env,c,n,d,false,false):c?O->GetMethodID(env,c,n,d):nullptr;}
static jmethodID safe_GetStaticMethodID(JNIEnv *env,jclass c,const char *n,const char *d){return calamus_active()?(jmethodID)calamus_jni_member(O,env,c,n,d,false,true):c?O->GetStaticMethodID(env,c,n,d):nullptr;}
// ---- instance fields ----
#define GET_FIELD(T, Name) \
    static T safe_Get##Name##Field(JNIEnv *env, jobject obj, jfieldID id) { return obj && id ? O->Get##Name##Field(env, obj, id) : (T)0; }
#define SET_FIELD(T, Name) \
    static void safe_Set##Name##Field(JNIEnv *env, jobject obj, jfieldID id, T v) { if (obj && id) O->Set##Name##Field(env, obj, id, v); }
#define FIELD(T, Name) GET_FIELD(T, Name) SET_FIELD(T, Name)
FIELD(jobject, Object) FIELD(jboolean, Boolean) FIELD(jbyte, Byte) FIELD(jchar, Char) FIELD(jshort, Short)
FIELD(jint, Int) FIELD(jlong, Long) FIELD(jfloat, Float) FIELD(jdouble, Double)

// ---- static fields (null class or ID) ----
#define GET_SFIELD(T, Name) \
    static T safe_GetStatic##Name##Field(JNIEnv *env, jclass c, jfieldID id) { return c && id ? O->GetStatic##Name##Field(env, c, id) : (T)0; }
#define SET_SFIELD(T, Name) \
    static void safe_SetStatic##Name##Field(JNIEnv *env, jclass c, jfieldID id, T v) { if (c && id) O->SetStatic##Name##Field(env, c, id, v); }
#define SFIELD(T, Name) GET_SFIELD(T, Name) SET_SFIELD(T, Name)
SFIELD(jobject, Object) SFIELD(jboolean, Boolean) SFIELD(jbyte, Byte) SFIELD(jchar, Char) SFIELD(jshort, Short)
SFIELD(jint, Int) SFIELD(jlong, Long) SFIELD(jfloat, Float) SFIELD(jdouble, Double)

// ---- instance / static / nonvirtual calls: the varargs form forwards to the va_list form ----
#define CALL(T, Name) \
    static T safe_Call##Name##Method(JNIEnv *env, jobject obj, jmethodID m, ...) { \
        if (!obj || !m) return (T)0; \
        va_list ap; va_start(ap, m); T r = O->Call##Name##MethodV(env, obj, m, ap); va_end(ap); return r; } \
    static T safe_Call##Name##MethodV(JNIEnv *env, jobject obj, jmethodID m, va_list ap) { \
        return obj && m ? O->Call##Name##MethodV(env, obj, m, ap) : (T)0; } \
    static T safe_Call##Name##MethodA(JNIEnv *env, jobject obj, jmethodID m, const jvalue *a) { \
        return obj && m ? O->Call##Name##MethodA(env, obj, m, a) : (T)0; } \
    static T safe_CallStatic##Name##Method(JNIEnv *env, jclass c, jmethodID m, ...) { \
        if (!c || !m) return (T)0; \
        va_list ap; va_start(ap, m); T r = O->CallStatic##Name##MethodV(env, c, m, ap); va_end(ap); return r; } \
    static T safe_CallStatic##Name##MethodV(JNIEnv *env, jclass c, jmethodID m, va_list ap) { \
        return c && m ? O->CallStatic##Name##MethodV(env, c, m, ap) : (T)0; } \
    static T safe_CallStatic##Name##MethodA(JNIEnv *env, jclass c, jmethodID m, const jvalue *a) { \
        return c && m ? O->CallStatic##Name##MethodA(env, c, m, a) : (T)0; } \
    static T safe_CallNonvirtual##Name##Method(JNIEnv *env, jobject obj, jclass c, jmethodID m, ...) { \
        if (!obj || !c || !m) return (T)0; \
        va_list ap; va_start(ap, m); T r = O->CallNonvirtual##Name##MethodV(env, obj, c, m, ap); va_end(ap); return r; }
#define CALLV() \
    static void safe_CallVoidMethod(JNIEnv *env, jobject obj, jmethodID m, ...) { \
        if (!obj || !m) return; \
        va_list ap; va_start(ap, m); O->CallVoidMethodV(env, obj, m, ap); va_end(ap); } \
    static void safe_CallVoidMethodV(JNIEnv *env, jobject obj, jmethodID m, va_list ap) { if (obj && m) O->CallVoidMethodV(env, obj, m, ap); } \
    static void safe_CallVoidMethodA(JNIEnv *env, jobject obj, jmethodID m, const jvalue *a) { if (obj && m) O->CallVoidMethodA(env, obj, m, a); } \
    static void safe_CallStaticVoidMethod(JNIEnv *env, jclass c, jmethodID m, ...) { \
        if (!c || !m) return; \
        va_list ap; va_start(ap, m); O->CallStaticVoidMethodV(env, c, m, ap); va_end(ap); } \
    static void safe_CallStaticVoidMethodV(JNIEnv *env, jclass c, jmethodID m, va_list ap) { if (c && m) O->CallStaticVoidMethodV(env, c, m, ap); } \
    static void safe_CallStaticVoidMethodA(JNIEnv *env, jclass c, jmethodID m, const jvalue *a) { if (c && m) O->CallStaticVoidMethodA(env, c, m, a); } \
    static void safe_CallNonvirtualVoidMethod(JNIEnv *env, jobject obj, jclass c, jmethodID m, ...) { \
        if (!obj || !c || !m) return; \
        va_list ap; va_start(ap, m); O->CallNonvirtualVoidMethodV(env, obj, c, m, ap); va_end(ap); }
CALL(jobject, Object) CALL(jboolean, Boolean) CALL(jbyte, Byte) CALL(jchar, Char) CALL(jshort, Short)
CALL(jint, Int) CALL(jlong, Long) CALL(jfloat, Float) CALL(jdouble, Double) CALLV()

static jobject safe_NewObject(JNIEnv *env, jclass c, jmethodID m, ...) {
    if (!c || !m) return 0;
    va_list ap; va_start(ap, m); jobject r = O->NewObjectV(env, c, m, ap); va_end(ap); return r;
}

// ---- objects, arrays, strings ----
// IsInstanceOf(null) is true by the JNI spec; every caller here uses it as "is a usable X", so null answers false
static jboolean safe_IsInstanceOf(JNIEnv *env, jobject obj, jclass c) { return obj && c ? O->IsInstanceOf(env, obj, c) : 0; }
static jclass safe_GetObjectClass(JNIEnv *env, jobject obj) { return obj ? O->GetObjectClass(env, obj) : 0; }
static jsize safe_GetArrayLength(JNIEnv *env, jarray a) { return a ? O->GetArrayLength(env, a) : 0; }
static jobject safe_GetObjectArrayElement(JNIEnv *env, jobjectArray a, jsize i) {
    if (!a || i < 0 || i >= O->GetArrayLength(env, a)) return 0;
    return O->GetObjectArrayElement(env, a, i);
}
static jsize safe_GetStringLength(JNIEnv *env, jstring s) { return s ? O->GetStringLength(env, s) : 0; }
static jsize safe_GetStringUTFLength(JNIEnv *env, jstring s) { return s ? O->GetStringUTFLength(env, s) : 0; }
static const jchar *safe_GetStringChars(JNIEnv *env, jstring s, jboolean *copy) { return s ? O->GetStringChars(env, s, copy) : 0; }
static void safe_ReleaseStringChars(JNIEnv *env, jstring s, const jchar *p) { if (s && p) O->ReleaseStringChars(env, s, p); }
static const char *safe_GetStringUTFChars(JNIEnv *env, jstring s, jboolean *copy) { return s ? O->GetStringUTFChars(env, s, copy) : 0; }
static void safe_ReleaseStringUTFChars(JNIEnv *env, jstring s, const char *p) { if (s && p) O->ReleaseStringUTFChars(env, s, p); }
static const jchar *safe_GetStringCritical(JNIEnv *env, jstring s, jboolean *copy) { return s ? O->GetStringCritical(env, s, copy) : 0; }
static void safe_ReleaseStringCritical(JNIEnv *env, jstring s, const jchar *p) { if (s && p) O->ReleaseStringCritical(env, s, p); }
static void safe_DeleteLocalRef(JNIEnv *env, jobject obj) { if (obj) O->DeleteLocalRef(env, obj); }
static void safe_DeleteGlobalRef(JNIEnv *env, jobject obj) { if (obj) O->DeleteGlobalRef(env, obj); }

static void build(JNINativeInterface_ &g_safe, const JNINativeInterface_ *orig) {
    // copy only the JDK 9..17 entries (up to GetModule): later slots do not exist in the game's older JVMs
    const char *src = (const char *)orig;
    char *dst = (char *)&g_safe;
    for (unsigned long long i = 0; i < __builtin_offsetof(JNINativeInterface_, IsVirtualThread); i++) dst[i] = src[i];
#define S(Fn) g_safe.Fn = safe_##Fn;
#define SF(Name) S(Get##Name##Field) S(Set##Name##Field) S(GetStatic##Name##Field) S(SetStatic##Name##Field)
#define SC(Name) S(Call##Name##Method) S(Call##Name##MethodV) S(Call##Name##MethodA) \
                 S(CallStatic##Name##Method) S(CallStatic##Name##MethodV) S(CallStatic##Name##MethodA) S(CallNonvirtual##Name##Method)
    S(GetFieldID) S(GetStaticFieldID) S(GetMethodID) S(GetStaticMethodID)
    SF(Object) SF(Boolean) SF(Byte) SF(Char) SF(Short) SF(Int) SF(Long) SF(Float) SF(Double)
    SC(Object) SC(Boolean) SC(Byte) SC(Char) SC(Short) SC(Int) SC(Long) SC(Float) SC(Double) SC(Void)
    S(NewObject) S(IsInstanceOf) S(GetObjectClass) S(GetArrayLength) S(GetObjectArrayElement)
    S(GetStringLength) S(GetStringUTFLength) S(GetStringChars) S(ReleaseStringChars) S(GetStringUTFChars)
    S(ReleaseStringUTFChars) S(GetStringCritical) S(ReleaseStringCritical) S(DeleteLocalRef) S(DeleteGlobalRef)
}

static volatile long g_lock;
extern "C" const JNINativeInterface_ *slinky_jni(JNIEnv *env) {
    const JNINativeInterface_ *orig = *env;
    unsigned n = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < n; ++i)
        if (__builtin_expect(g_origs[i] == orig, 1)) return &g_safes[i];
    while (__sync_lock_test_and_set(&g_lock, 1)) {}
    n = g_count;
    for (unsigned i = 0; i < n; ++i)
        if (g_origs[i] == orig) { __sync_lock_release(&g_lock); return &g_safes[i]; }
    const JNINativeInterface_ *result = orig;   // more tables than slots: the real one for that call
    if (n < sizeof g_origs / sizeof g_origs[0]) {
        build(g_safes[n], orig);
        g_origs[n] = orig;
        __atomic_store_n(&g_count, n + 1, __ATOMIC_RELEASE);   // publish only once every entry is in place
        result = &g_safes[n];
    }
    __sync_lock_release(&g_lock);
    return result;
}
