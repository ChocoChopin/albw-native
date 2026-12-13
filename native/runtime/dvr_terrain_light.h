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
static inline int dvr_terrain_light_resolve(const DvrTerrainLight *s,int course,int scene,int pending){
    return pending==-1&&course==s->course&&scene==s->scene&&!s->conflict?s->environment:-1;
}
#endif
