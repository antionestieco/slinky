#include "slinky/newmod.h"
FN(bool, java_call_static_mouse_is_button_down, (Jvm *, int));
FN(bool, java_get_key_binding_key_code, (Jvm *, jobject));
FN(double, time_now, ());
static double reset_until;
extern "C" bool tweaker_timer_input(Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->minecraft || !ctx->in_game) { reset_until = 0; return false; }
    Jvm *jvm = (Jvm *)ctx->jvm;
    auto t = slinky_jni(jvm->env);
    if (t->PushLocalFrame(jvm->env, 24) < 0) { t->ExceptionClear(jvm->env); return false; }
    bool input = java_call_static_mouse_is_button_down(jvm, 0) || java_call_static_mouse_is_button_down(jvm, 1);
    if (!input) {

        static jfieldID description;
        ext_field(jvm,&description,jvm->ids->KeyBinding,{"d","keyDescription","field_74515_c"},{"Ljava/lang/String;","Ljava/lang/String;","Ljava/lang/String;"},false);
        if(description && jvm->ids->GameSettings_keyBindings && jvm->ids->Minecraft_gameSettings && jvm->ids->EntityPlayer_inventory && jvm->ids->InventoryPlayer_currentItem){
            jobject settings=t->GetObjectField(jvm->env,(jobject)ctx->minecraft,jvm->ids->Minecraft_gameSettings);
            jobject inventory=t->GetObjectField(jvm->env,(jobject)ctx->player,jvm->ids->EntityPlayer_inventory);
            if(settings && inventory){
                auto bindings=(jobjectArray)t->GetObjectField(jvm->env,settings,jvm->ids->GameSettings_keyBindings);
                int current=t->GetIntField(jvm->env,inventory,jvm->ids->InventoryPlayer_currentItem);
                if(bindings){int n=t->GetArrayLength(jvm->env,bindings);if(n>256)n=256;
                    for(int i=0;i<n&&!input;i++){
                        jobject key=t->GetObjectArrayElement(jvm->env,bindings,i);if(!key)continue;
                        auto name=(jstring)t->GetObjectField(jvm->env,key,description);
                        if(name){
                            const char *text=t->GetStringUTFChars(jvm->env,name,nullptr);
                            if(text){const char prefix[]="key.hotbar.";int k=0;while(prefix[k]&&text[k]==prefix[k])k++;
                                if(!prefix[k] && text[k]>='1' && text[k]<='9' && text[k+1]==0 && text[k]-'1'!=current && java_get_key_binding_key_code(jvm,key))input=true;
                                t->ReleaseStringUTFChars(jvm->env,name,text);
                            }
                            t->DeleteLocalRef(jvm->env,name);
                        }
                        t->DeleteLocalRef(jvm->env,key);
                    }
                }
            }
        }

    }
    if (t->ExceptionCheck(jvm->env)) { t->ExceptionClear(jvm->env); input = false; }
    t->PopLocalFrame(jvm->env, 0);
    double now = time_now();
    if (input) reset_until = now + 0.1;
    return input || now < reset_until;
}
