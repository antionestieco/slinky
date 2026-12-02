from pathlib import Path
from datetime import datetime
import re,subprocess
backup=Path('docs')/('inline-chat-backup-'+datetime.now().strftime('%Y%m%d-%H%M%S'));backup.mkdir()
for f in ['src/logic/chat_prefix.cpp','include/slinky/chat_prefix.h','src/engine/jni/hook_installer.cpp','src/engine/jni/classfile_hooks.cpp','src/engine/jni/hook_tables.inc']:(backup/f.replace('/','__')).write_bytes(Path(f).read_bytes())
p=Path('src/engine/jni/hook_tables.inc');s=p.read_text().replace('kNatives[23]', 'kNatives[24]').replace('static const struct { const char *name, *desc; void *fn; } kNatives', 'extern "C" float hook_render_unicode_char(JNIEnv *,jclass,jobject,jchar,jboolean);\nstatic const struct { const char *name, *desc; void *fn; } kNatives').replace('    {"getMouseOver",','    {"renderUnicodeChar", "(Ljava/lang/Object;CZ)F", (void *)hook_render_unicode_char},\n    {"getMouseOver",',1);p.write_text(s)
entries=re.findall(r'\{"(\w+)", "([^"]+)", \(void \*\)',s[:s.index('static const NativeRef')])
def parse(d,i):
 c=d[i];names={'V':'void','Z':'boolean','C':'char','I':'int','F':'float','D':'double','J':'long','B':'byte','S':'short'}
 if c=='L':j=d.index(';',i);return d[i+1:j].replace('/','.'),j+1
 if c=='[':t,j=parse(d,i+1);return t+'[]',j
 return names[c],i+1
lines=['public final class SlinkyHooks14 {']
for name,d in entries:
 i=1;args=[]
 while d[i]!=')':t,i=parse(d,i);args.append(t+' a'+str(len(args)))
 ret,_=parse(d,i+1);lines.append(' public static native '+ret+' '+name+'('+','.join(args)+');')
lines.append('}')
f=Path('tools/chat-inline-bridge');f.mkdir(parents=True,exist_ok=True);(f/'SlinkyHooks14.java').write_text('\n'.join(lines))
subprocess.run(['javac','--release','8',str(f/'SlinkyHooks14.java')],check=True)
data=(f/'SlinkyHooks14.class').read_bytes();Path('src/engine/jni/hook_bridge_class.h').write_text('// Generated from tools/chat-inline-bridge/SlinkyHooks14.java, Java 8 target.\n#pragma once\nstatic const unsigned char slinky_hook_bridge_class[]={\n'+',\n'.join(','.join(str(x) for x in data[i:i+24]) for i in range(0,len(data),24))+'\n};\n')
print('Bridge native count:',len(entries))
p=Path('src/engine/jni/hook_installer.cpp');s=p.read_text().replace('#include "hook_tables.inc"','#include "hook_tables.inc"\n#include "hook_bridge_class.h"\nextern "C" const char slinky_hook_bridge_name[]="SlinkyHooks14";\nextern "C" bool slinky_chat_inline_prepare(Jvm *);\nextern "C" void slinky_chat_inline_hook_state(bool);\nextern "C" HookRec hooked_class_font_renderer;')
s=s.replace('g_natives[9][6]','g_natives[10][6]').replace('g_pats[9][3]','g_pats[10][3]').replace('g_ents[32]','g_ents[64]')
s=s.replace('    JNINativeMethod natives[23];','    const int native_count=sizeof(kNatives)/sizeof(kNatives[0]);\n    JNINativeMethod natives[24];').replace('i < 23;','i < native_count;').replace('env, str_slinkyhooks13,','env, slinky_hook_bridge_name,').replace('hook_installer_class_file_slinkyhooks13,\n                      hook_installer_its_length, natives, 23,','(const jbyte *)slinky_hook_bridge_class,\n                      sizeof(slinky_hook_bridge_class), natives, native_count,')
needle='    build_records(ids, kHooks[ids->variant][ids->names]);'
s=s.replace(needle,needle+r'''
    if(slinky_chat_inline_prepare(jvm)){
        static const char *owners[]={"avn","net/minecraft/client/gui/FontRenderer","net/minecraft/client/gui/FontRenderer"};
        static const char *names[]={"b","renderUnicodeChar","func_78277_a"};
        int mapping=ids->names;
        g_natives[9][0]=MHook{"renderUnicodeChar","(Ljava/lang/Object;CZ)F",0};
        g_ents[g_nents]=HookEnt{owners[mapping],names[mapping],"(CZ)F",INVOKE_VIRTUAL,&g_natives[9][0].ref};
        g_pats[9][0]=MethodPat{(const char *)-1,(const char *)-1,&g_ents[g_nents++],1};
        hooked_class_font_renderer=HookRec{ids->FontRenderer,g_natives[9],1,g_pats[9],1};
    }
''')
s=s.replace('    __atomic_exchange_n(&classfile_hooks_1_while_hooks_are_installed, 1,',r'''    if(hooked_class_font_renderer.cls){
        jclass one=hooked_class_font_renderer.cls;
        if(JVMTI(jvmti, RETRANSFORM_CLASSES, Retransform)(jvmti,1,&one))slinky_chat_inline_hook_state(false);
    }
    __atomic_exchange_n(&classfile_hooks_1_while_hooks_are_installed, 1,''');p.write_text(s)
p=Path('src/engine/jni/classfile_hooks.cpp');s=p.read_text().replace('struct HookCls { jobject cls; void *data; int len; char padding_14[0x14]; };', 'struct HookCls { jobject cls; void *data; int len; char padding_14[0x14]; };\nextern "C" HookCls hooked_class_font_renderer={};\nextern "C" const char slinky_hook_bridge_name[];\nextern "C" void slinky_chat_inline_hook_state(bool);')
s=s.replace('#undef TRY\n    return;', '#undef TRY\n    if(hooked_class_font_renderer.cls && slinky_jni(env)->IsSameObject(env,hooked_class_font_renderer.cls,redefined)){pctx=&hooked_class_font_renderer;goto found;}\n    return;',1).replace('outLen, str_slinkyhooks13,','outLen, slinky_hook_bridge_name,')
s=s.replace('            __sync_val_compare_and_swap(&classfile_hooks_first_error, 0, err);\n            return;', '            if(pctx==&hooked_class_font_renderer)slinky_chat_inline_hook_state(false);\n            else __sync_val_compare_and_swap(&classfile_hooks_first_error, 0, err);\n            return;',1)
s=s.replace('        *newData = mem;','        if(pctx==&hooked_class_font_renderer)slinky_chat_inline_hook_state(sites>0);\n        *newData = mem;',1)
s=s.replace('    __sync_val_compare_and_swap(&classfile_hooks_first_error, 0, err);\n}\n\n// ---- JNI bridge', '    if(pctx==&hooked_class_font_renderer)slinky_chat_inline_hook_state(false);\n    else __sync_val_compare_and_swap(&classfile_hooks_first_error, 0, err);\n}\n\n// ---- JNI bridge',1)
s=s.replace('jclass classes[9] =', 'jclass classes[10] =').replace('hooked_class_entity_living_base.cls};','hooked_class_entity_living_base.cls,hooked_class_font_renderer.cls};').replace('(jvmti, 9, classes)', '(jvmti, hooked_class_font_renderer.cls?10:9, classes)').replace('    g_disarming = 0;\n    if (JVMTI', '    slinky_chat_inline_hook_state(false);\n    g_disarming = 0;\n    if (JVMTI',1);p.write_text(s)
