// Slot 20 (EV_WORLD_CHANGE, event 0x14) fires on every block set and chunk load/unload, not only on a world switch.
// world_event_is_new_world() lets a "world change" handler reset only when the World object really changed.
// Each caller keeps its own weak ref slot. The first call only records the world.
#include "slinky/newmod.h"

FN(void *, get_minecraft, (Jvm *jvm));
FN(void *, get_world, (Jvm *jvm, void *minecraft));

struct WsEvent { long long type; Jvm *jvm; };

extern "C" bool world_event_is_new_world(void *event, void **weak_slot) {
    WsEvent *e = (WsEvent *)event;
    if (!e || !e->jvm || !e->jvm->env || !weak_slot) return false;
    Jvm *j = e->jvm;
    void *mc = get_minecraft(j);
    if (!mc) return false;
    jobject world = (jobject)get_world(j, mc);
    if (!world) return false;
    const JNINativeInterface_ *t = slinky_jni(j->env);
    jweak old = (jweak)*weak_slot;
    if (old && t->IsSameObject(j->env, old, world)) return false;
    if (old) t->DeleteWeakGlobalRef(j->env, old);
    *weak_slot = t->NewWeakGlobalRef(j->env, world);
    if (t->ExceptionCheck(j->env)) t->ExceptionClear(j->env);
    return old != 0;
}
