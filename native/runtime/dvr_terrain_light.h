/* Current submission's authoritative native room-light evidence. No resident
 * or outgoing room is allowed to nominate a replacement environment. */
#ifndef DVR_TERRAIN_LIGHT_H
#define DVR_TERRAIN_LIGHT_H
typedef struct {
    int course, scene, environment, conflict;
} DvrTerrainLight;

static inline DvrTerrainLight dvr_terrain_light_begin(int course,int scene){
    return (DvrTerrainLight){course,scene,-1,0};
}
static inline void dvr_terrain_light_note(DvrTerrainLight *s,int course,int scene,int environment){
    if(s->course<0||s->scene<0||course!=s->course||scene!=s->scene||environment<0||environment>65535)return;
    if(s->environment<0)s->environment=environment;
    else if(s->environment!=environment)s->conflict=1;
}
/* Lighting authority is not coverage authority. A visible subset of the
 * exact current native terrain still carries the authentic room environment.
 * Do not require its entire mesh list to have passed native culling. */
static inline int dvr_terrain_light_observe(DvrTerrainLight *s,int course,int scene,
        int environment,int exact_identity,int enabled,int listed,int hidden,
        int passes,int added,int optical_rejected){
    if(!s||s->course<0||s->scene<0||course!=s->course||scene!=s->scene||
       environment<0||environment>65535||!exact_identity||!enabled||
       !listed||hidden||!passes||added<=0||optical_rejected)return 0;
    dvr_terrain_light_note(s,course,scene,environment);
    return 1;
}
static inline int dvr_terrain_coverage_complete(int added,int n0,int n1){
    return added>0&&n0>=0&&n1>=0&&n0<=4096&&n1<=4096&&added==n0+n1;
}
static inline int dvr_terrain_light_resolve(const DvrTerrainLight *s,int course,int scene,int pending){
    return pending==-1&&course==s->course&&scene==s->scene&&!s->conflict?s->environment:-1;
}
#endif
