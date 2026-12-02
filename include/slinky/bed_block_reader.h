// Native chunk-backed block reader shared with the Bed Plates port.
#pragma once
struct BedReader { Jvm *jvm; jobject world; const JNINativeInterface_ *t; int cx, cz; jobjectArray secs; bool have; bool wide; };
static unsigned bed_read(BedReader &r, int x, int y, int z) {
    if (y < 0 || y > 255) return 0;
    int cx = x >> 4, cz = z >> 4;
    JNIEnv *env = r.jvm->env;
    if (!r.have || cx != r.cx || cz != r.cz) {
        if (r.secs) r.t->DeleteLocalRef(env, r.secs);
        r.secs = nullptr;
        r.have = true;
        r.cx = cx;
        r.cz = cz;
        jobject chunk = java_world_get_chunk_from_chunk_coords(r.jvm, r.world, cx, cz);
        if (chunk) {
            r.secs = (jobjectArray)java_get_chunk_storage_arrays(r.jvm, chunk);
            r.t->DeleteLocalRef(env, chunk);
        }
        if (r.t->ExceptionCheck(env)) { r.t->ExceptionClear(env); r.secs = nullptr; }
    }
    if (!r.secs) return 0;
    jobject sec = r.t->GetObjectArrayElement(env, r.secs, y >> 4);
    if (!sec) return 0;
    jarray ids = (jarray)java_get_id_b20(r.jvm, sec);
    unsigned v = 0;
    if (ids) {
        int i = (y & 15) << 8 | (z & 15) << 4 | (x & 15);
        if (r.wide) {
            jchar c = 0;
            r.t->GetCharArrayRegion(env, ids, i, 1, &c);
            v = c;
        } else {
            jbyte b = 0;
            r.t->GetByteArrayRegion(env, ids, i, 1, &b);
            v = (unsigned char)b;
        }
        r.t->DeleteLocalRef(env, ids);
    }
    r.t->DeleteLocalRef(env, sec);
    if (r.t->ExceptionCheck(env)) { r.t->ExceptionClear(env); return 0; }
    return v;
}
