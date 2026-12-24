#pragma once
// The original .POS clocks run at 36 Hz. Reuse the scenery triangle
// renderer and depth buckets so bridges and buildings can occlude movers.
extern const struct vertex actor_vertices[];
static struct vertex transformed[384];
static int16_t actor_depth[ACTOR_SLOTS] SCENE_RAM;

static ROM_FN void rotate_actor(const struct vertex *v,int n,const struct keyframe *k) {
    int cx=sin_turn(k->ax+256)>>6, sx=sin_turn(k->ax)>>6;
    int cy=sin_turn(k->ay+256)>>6, sy=sin_turn(k->ay)>>6;
    int cz=sin_turn(k->az+256)>>6, sz=sin_turn(k->az)>>6;
    for (int j=0;j<n;j++,v++) {
        int y=(v->y*cx-v->z*sx)>>14,z=(v->z*cx+v->y*sx)>>14;
        int x=(v->x*cy-z*sy)>>14;
        z=(z*cy+v->x*sy)>>14;
        transformed[j]=(struct vertex){(x*cz-y*sz)>>14,(x*sz+y*cz)>>14,z};
    }
}

// At most two flashing track markers are close enough for a halo.
static struct beacon { int x,z,h,frame; } beacons[2];
static int beacon_count;
static ROM_FN void schedule_scenery(struct sort_inputs *s);
static ROM_FN int draw_scenery(int n);

static __attribute__((long_call,noinline,optimize("Os"))) void animate_world(struct sort_inputs *s) {
    const struct scene_range *scene=scenes+circuit;
    int t=(race.ticks+after_finish)/2,visible=0,train=0;
    beacon_count=0;
    int end=scene->actor+scene->actors;
    const unsigned *a0=nearby[0][((camera_x+32768)>>9)&127];
    const unsigned *a1=nearby[1][((camera_z+32768)>>9)&127];
    unsigned local[2]={(a0[0]&a1[0])|flying[0],(a0[1]&a1[1])|flying[1]};
    for (int n=scene->actor;n<end || (local[0]|local[1]);n++) {
        int m=n;
        const struct keyframe *k;
        if (n>=end) {
            int bank=!local[0],i=bank*32+__builtin_ctz(local[bank]);
            local[bank]&=local[bank]-1;
            m=end+i;
            k=&props[i].pose;
        } else k=motion+actors[m].key+motion_frame(t,actors[m].count);
        int dx=k->x-camera_x,dz=k->z-camera_z,y=k->y-camera_y;
        int x=(dx*rotation_x+dz*rotation_z)>>14;
        int z=(dz*rotation_x-dx*rotation_z)>>14;
        int d=distance+((pitch_c*y-pitch_s*z)>>8), h=(pitch_s*y+pitch_c*z)>>8;
        int margin=radii[m];
        int w=d*105/256+margin,b=d*70/256+margin;
        if (d< -margin || x< -w || x>w || h< -b || h>b) continue;
        const struct actor a=actors[m];
        struct projection_inputs cam=proj;
        cam.x=-dx; cam.z=-dz; cam.y=-y;
        cam.vertices=actor_vertices+a.base;
        if (k->ax || k->ay || k->az) {
            rotate_actor(cam.vertices,a.nv,k);
            cam.vertices=transformed;
        }
        unsigned flags=15;
        for (int i=0;i<a.nv;i++) {
            const struct vertex *v=cam.vertices+i;
            actor_y[a.slot+i]=k->y+v->y;
            int rz=z+((v->z*rotation_x-v->x*rotation_z)>>14);
            actor_depth[a.slot+i]=distance+((205*(v->y+y)-154*rz)>>8);
            flags&=project_vertex(i,actor_cache+a.slot+i,&cam);
        }
        if (flags) continue;
        int before=s->submitted;
        for (int j=a.first;j<a.first+a.nf;j++) {
            const struct triangle *face=level->world+j;
            unsigned u=face->p[0].index-12288,v=face->p[1].index-12288,r=face->p[2].index-12288;
            if (actor_cache[u].stamp & actor_cache[v].stamp & actor_cache[r].stamp & 15) continue;
            int bucket=(actor_depth[u]+actor_depth[v]+actor_depth[r])/24-(m>=end ? 15 : 6);
            if (bucket<0) bucket=0;
            if (bucket>511) bucket=511;
            chain[j]=s->head[bucket];
            s->head[bucket]=j+1;
            if (bucket<s->first) s->first=bucket;
            if (bucket>s->last) s->last=bucket;
            s->submitted++;
        }
        if (m>=end) {
            if (a.id==154 && beacon_count<2 && s->submitted!=before && !props[m-end].air) {
                unsigned phase=((unsigned)t+4u*(m-end))%30;
                if (phase<6) beacons[beacon_count++]=(struct beacon){
                    k->x,k->z,level->y-k->y+20,phase-(phase>=3)};
            }
            continue;
        }
        visible+=s->submitted!=before;
        if (circuit==2 && a.id>=209 && a.id<=211) train+=s->submitted-before;
    }
    volatile unsigned *out=(volatile unsigned *)0x02000220;
    report_props();
    out[0]=visible;
    out[1]=train;
    out[2]=t;
    out[3]=impacts[0].hits;
    out[4]=impacts[0].kind;
    out[5]=impacts[1].hits+impacts[2].hits+impacts[3].hits+impacts[4].hits+impacts[5].hits;
}
