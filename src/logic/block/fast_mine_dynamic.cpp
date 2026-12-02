// Fast Mine - OpenJade "Dynamic Speed" (Fast Break): a second speed for the right tool on the right block, and
// "Ignore mining fatigue". Fast Mine keeps its own method (scale the first hit's progress, logic/block/fast_mine.cpp);
// this only picks which speed it uses. Source: JadeClient jade/client/module/player/FastBreak.java.
#include "slinky/newmod.h"

extern "C" BoolSetting fast_mine_dynamic_speed;     // "Dynamic speed"
extern "C" NumSetting fast_mine_faster_speed;       // "Faster speed" (used for the dynamic tool/block pairs)
extern "C" BoolSetting fast_mine_ignore_fatigue;    // "Ignore mining fatigue"
extern "C" unsigned char fast_mine_dynamic_active = 0;   // last pick, for the overlay suffix

FN(jobject, java_get_minecraft_player_controller, (Jvm *jvm, void *minecraft));
FN(jfloat, java_get_player_controller_mp_cur_block_damage_mp, (Jvm *jvm, void *player_controller_mp));
FN(void, java_set_player_controller_mp_cur_block_damage_mp, (Jvm *jvm, void *player_controller_mp, float value));
FN(jint, java_get_player_controller_mp_block_hit_delay, (Jvm *jvm, void *player_controller_mp));
FN(void, java_set_player_controller_mp_block_hit_delay, (Jvm *jvm, void *player_controller_mp, int value));
FN(jboolean, java_get_player_controller_mp_is_hitting_block, (Jvm *jvm, void *player_controller_mp));
FN(bool, is_in_game, (Jvm *jvm, void *minecraft));   // Minecraft.inGameHasFocus
FN(void *, item_held_hotbar_slot, (Jvm *jvm, void *ent));   // getHeldItem().getItem() (0 = empty hand)
FN(jint, java_call_static_item_get_id_from_item, (Jvm *jvm, void *item));
FN(jobject, get_block_from_pos, (Jvm *jvm, void *a1));     // IBlockState.getBlock()
FN(jint, get_block_id, (Jvm *jvm, void *block));            // Block.getIdFromBlock
FN(jobject, java_potion_potion_types, (Jvm *jvm, unsigned k));
FN(jobject, java_call_entity_living_base_get_active_potion_effect, (Jvm *jvm, void *entity_living_base, void *value));

// vanilla 1.8.9 item / block ids (Items.* / Blocks.* identity checks in Jade)
enum {
    ITEM_WOODEN_PICKAXE = 270, ITEM_WOODEN_AXE = 271, ITEM_IRON_PICKAXE = 257, ITEM_IRON_AXE = 258,
    ITEM_DIAMOND_PICKAXE = 278, ITEM_DIAMOND_AXE = 279, ITEM_GOLDEN_PICKAXE = 285, ITEM_SHEARS = 359,
    BLOCK_PLANKS = 5, BLOCK_LOG = 17, BLOCK_BED = 26, BLOCK_WOOL = 35, BLOCK_CLAY = 82, BLOCK_END_STONE = 121,
    BLOCK_STAINED_HARDENED_CLAY = 159, BLOCK_LOG2 = 162, BLOCK_HARDENED_CLAY = 172,
};
static const unsigned POTION_DIG_SLOWDOWN = 4;   // Potion.digSlowdown

// ---- Java members the start-up ID table lacks (resolved once; 0 = unavailable, feature skipped) ----
static jfieldID f_current_block;        // PlayerControllerMP.currentBlock (BlockPos)
static jfieldID f_capabilities;         // EntityPlayer.capabilities
static jclass c_capabilities;           // PlayerCapabilities
static jfieldID f_is_creative;          // PlayerCapabilities.isCreativeMode
static jmethodID m_ctrl_is_creative;    // PlayerControllerMP.isInCreativeMode() fallback
static unsigned char looked_up;

static void lookup(Jvm *jvm) {
    if (looked_up) return;
    looked_up = 1;   // one attempt per session: a missing member must not retry (and throw) every tick
    JIds *ids = jvm->ids;
    ext_field(jvm, &f_current_block, (jclass)ids->PlayerControllerMP, {"c", "currentBlock", "field_178895_c"},
              {"Lcj;", "Lnet/minecraft/util/BlockPos;", "Lnet/minecraft/util/BlockPos;"}, false);
    ext_field(jvm, &f_capabilities, (jclass)ids->EntityPlayer, {"bA", "capabilities", "field_71075_bZ"},
              {"Lwl;", "Lnet/minecraft/entity/player/PlayerCapabilities;", "Lnet/minecraft/entity/player/PlayerCapabilities;"}, false);
    ext_class(jvm, &c_capabilities, {"wl", "net/minecraft/entity/player/PlayerCapabilities", "net/minecraft/entity/player/PlayerCapabilities"});
    ext_field(jvm, &f_is_creative, c_capabilities, {"d", "isCreativeMode", "field_75098_d"}, {"Z", "Z", "Z"}, false);
    ext_method(jvm, &m_ctrl_is_creative, (jclass)ids->PlayerControllerMP, {"h", "isInCreativeMode", "func_78758_h"},
               {"()Z", "()Z", "()Z"}, false);
}

// mc.thePlayer.capabilities.isCreativeMode
static bool is_creative(Jvm *jvm, void *player, void *controller) {
    auto t = JNI(jvm);
    if (f_capabilities && f_is_creative) {
        jobject caps = t->GetObjectField(jvm->env, (jobject)player, f_capabilities);
        if (caps) {
            bool r = t->GetBooleanField(jvm->env, caps, f_is_creative) != 0;
            t->DeleteLocalRef(jvm->env, caps);
            return r;
        }
        return false;
    }
    if (m_ctrl_is_creative && controller) {
        bool r = t->CallBooleanMethod(jvm->env, (jobject)controller, m_ctrl_is_creative) != 0;
        if (t->ExceptionCheck(jvm->env)) { t->ExceptionClear(jvm->env); r = false; }
        return r;
    }
    return false;
}

static int held_item_id(Jvm *jvm, void *player) {
    void *item = item_held_hotbar_slot(jvm, player);
    if (!item) return -1;
    int id = java_call_static_item_get_id_from_item(jvm, item);
    JNI(jvm)->DeleteLocalRef(jvm->env, (jobject)item);
    return id;
}

// Jade YRVfb(item, block): the "faster" tool/block pairs
static bool dynamic_pair(int item, int block) {
    if (block == BLOCK_BED) return true;
    bool good_pick = item == ITEM_IRON_PICKAXE || item == ITEM_GOLDEN_PICKAXE || item == ITEM_DIAMOND_PICKAXE;
    if (good_pick && (block == BLOCK_END_STONE || block == BLOCK_HARDENED_CLAY || block == BLOCK_STAINED_HARDENED_CLAY || block == BLOCK_CLAY))
        return true;
    if (item == ITEM_SHEARS && block == BLOCK_WOOL) return true;
    bool good_axe = item == ITEM_IRON_AXE || item == ITEM_DIAMOND_AXE;
    return good_axe && (block == BLOCK_PLANKS || block == BLOCK_LOG || block == BLOCK_LOG2);
}

// Jade ykhL1(pos): Dynamic Speed on and the held tool / hit block is a faster pair
static bool use_faster(Jvm *jvm, void *world, void *player, jobject pos) {
    if (!fast_mine_dynamic_speed.value || !world || !player || !pos) return false;
    auto t = JNI(jvm);
    jobject state = t->CallObjectMethod(jvm->env, (jobject)world, (jmethodID)jvm->ids->World_getBlockState, pos);
    if (t->ExceptionCheck(jvm->env)) { t->ExceptionClear(jvm->env); state = 0; }
    if (!state) return false;
    jobject block = get_block_from_pos(jvm, state);
    t->DeleteLocalRef(jvm->env, state);
    if (!block) return false;
    int block_id = get_block_id(jvm, block);
    t->DeleteLocalRef(jvm->env, block);
    return dynamic_pair(held_item_id(jvm, player), block_id);
}

// Jade lxCdn(pos): the speed Fast Mine uses for the block at the controller's currentBlock
extern "C" float fast_mine_pick_speed(Jvm *jvm, void *world, void *player, void *controller, float base) {
    fast_mine_dynamic_active = 0;
    if (!jvm || !jvm->ids || !jvm->env || !player || !controller) return base;
    if (!fast_mine_dynamic_speed.value && !fast_mine_ignore_fatigue.value) return base;
    lookup(jvm);
    if (is_creative(jvm, player, controller)) return base;
    auto t = JNI(jvm);
    float speed = base;
    // Jade getHitBlockPos(): currentBlock only while isHittingBlock (else null = normal speed)
    if (fast_mine_dynamic_speed.value && f_current_block && java_get_player_controller_mp_is_hitting_block(jvm, controller)) {
        jobject pos = t->GetObjectField(jvm->env, (jobject)controller, f_current_block);
        if (pos) {
            if (use_faster(jvm, world, player, pos)) {
                speed = fast_mine_faster_speed.value;
                fast_mine_dynamic_active = 1;
            }
            t->DeleteLocalRef(jvm->env, pos);
        }
    }
    if (fast_mine_ignore_fatigue.value) {
        jobject potion = java_potion_potion_types(jvm, POTION_DIG_SLOWDOWN);
        jobject effect = potion ? java_call_entity_living_base_get_active_potion_effect(jvm, player, potion) : 0;
        if (potion) t->DeleteLocalRef(jvm->env, potion);
        if (effect) {   // Jade: mining fatigue active -> fixed speed
            t->DeleteLocalRef(jvm->env, effect);
            int item = held_item_id(jvm, player);
            speed = (item != ITEM_WOODEN_AXE && item != ITEM_WOODEN_PICKAXE) ? 2.5f : 1.8f;
        }
    }
    return speed > 1.0f ? speed : 1.0f;
}
