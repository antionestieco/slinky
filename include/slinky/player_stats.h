#pragma once
// Player stats cache (src/modules/utility/stats_api.cpp): Aurora without a key, the Hypixel API with one, or Prism.
#include "slinky/stats_http.h"
#include <nanovg.h>
struct cJSON;
struct PlayerStats {char name[32],uuid[40],rank[32];unsigned generation;int phase,status;double updated,last_use,requested;bool ready,nicked; cJSON *json,*player;
 /* Aurora ping history (api.bordic.xyz/v3/player/ping, keyless): the newest day's average in ms; 0 = no data / not asked yet */
 int ping_ms;bool ping_pending;double ping_updated,ping_requested,ping_retry;};
struct PlayerStatValues {double kills,deaths,wins,losses,finals,final_deaths,beds,level,winstreak,best_winstreak,kdr,wlr,fkdr;};
extern "C" void player_stats_pump(Jvm *);
extern "C" PlayerStats *player_stats_lookup(Jvm *,const char *name,const char *uuid);
extern "C" PlayerStatValues player_stats_values(PlayerStats *,const char *game,const char *prefix);
extern "C" void player_stats_clear();
extern "C" int bedwars_level(double);
