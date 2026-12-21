/* map_system.cpp - LINUX VE WINDOWS UYUMLU FIXED */
/* windows.h gereksiz - hicbir Windows API kullanilmiyor */
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <cmath>
#include <algorithm>
#include <climits>
#include <queue>
#include <sstream>
#include <memory>
#include <new>
#include "../../src/nvgt_plugin.h"
#include <scriptarray.h>
using namespace std;
const int FRAME_SIZES[]={8192,256,32};
const int TOTAL_FRAMES=3;
const int WALL_COST=10;
const int MAX_COORD_LIMIT=1000000;
const int MIN_COORD_LIMIT=-1000000;
const long long HASH_OFFSET=1000000;
struct MapVector3{
float x,y,z;
};
void ConstructVector3(MapVector3* thisPointer){
new(thisPointer)MapVector3();
thisPointer->x=0;thisPointer->y=0;thisPointer->z=0;
}
void ConstructVector3Init(float x,float y,float z,MapVector3* thisPointer){
new(thisPointer)MapVector3();
thisPointer->x=x;thisPointer->y=y;thisPointer->z=z;
}
struct ClimateInfo{
bool found;
bool is_interior;
double temp;
float min_temp;
float max_temp;
};
void ConstructClimateInfo(ClimateInfo* thisPointer){
new(thisPointer)ClimateInfo();
thisPointer->found=false;
thisPointer->is_interior=false;
thisPointer->temp=0.0;
thisPointer->min_temp=0.0f;
thisPointer->max_temp=0.0f;
}
inline unsigned long long get_coord_hash(int x,int y,int z){
unsigned long long ux=(long long)x+HASH_OFFSET;
unsigned long long uy=(long long)y+HASH_OFFSET;
unsigned long long uz=(long long)z+HASH_OFFSET;
return(ux<<42)|(uy<<21)|uz;
}
inline unsigned long long get_chunk_hash(float x,float y,float z,int frame_size){
if(frame_size<=0)frame_size=32;
int cx=floor(x/frame_size);
int cy=floor(y/frame_size);
int cz=floor(z/frame_size);
unsigned long long ux=(long long)cx+HASH_OFFSET;
unsigned long long uy=(long long)cy+HASH_OFFSET;
unsigned long long uz=(long long)cz+HASH_OFFSET;
return(ux<<42)|(uy<<21)|uz;
}
int get_appropriate_frame_index(float min_x,float max_x,float min_y,float max_y,float min_z,float max_z){
float dx=max_x-min_x;
float dy=max_y-min_y;
float dz=max_z-min_z;
for(int i=0;i<TOTAL_FRAMES;i++){
if(dx>=FRAME_SIZES[i]||dy>=FRAME_SIZES[i]||dz>=FRAME_SIZES[i])return i;
}
return TOTAL_FRAMES-1;
}
struct MapObject{
int id;
string type;
float min_x,max_x,min_y,max_y,min_z,max_z;
bool trackable;
bool stair;
bool is_wall;
/* The frame register_object_to_chunks listed the stored object in, -1 until
   then (and for an object it never lists), so unregister never reads garbage. */
int frame_index=-1;
bool contains(float x,float y,float z)const{
return(x>=min_x&&x<=max_x&&y>=min_y&&y<=max_y&&z>=min_z&&z<=max_z);
}
};
/* ============================================================
   CELL INDEX (map_index_enable) - additive, see the block after all_maps
   ============================================================ */
/* A map that opts in keeps, next to its chunks, an index that answers what
   top_object_at and map_is_stair answer, by the same rule, without their
   linear scans (an id whose objects share one chunk vector entry, -1 above
   all, made a cell cost every object of that id). Every object is a slot
   holding its box and its order key: its id, then its place under that id,
   the order top_object_at picks by (the highest id wins, and under one id the
   last one added). A slot is listed in the buckets of the finest of three
   grids where it meets at most IX_SPREAD of them, else in big; the slots of a
   bucket stay descending by key, so a lookup walks the point's one bucket per
   grid from the highest key down to the best key found so far. Stairs get a
   set of their own. Grids are flatter than wide (floors stack, walls stand
   tall). */
const int IX_LEVELS=3;
const int IX_SHIFT_XY[IX_LEVELS]={3,7,12};
const int IX_SHIFT_Z[IX_LEVELS]={2,5,9};
const long long IX_SPREAD=64;
/* The most bucket entries one set may hold (4 bytes each plus the table); a
   slot that would pass it goes coarser, then to big. */
const long long IX_BUDGET=4000000;
const unsigned long long IX_EMPTY=~0ull;
const unsigned long long IX_GOLD=0x9E3779B97F4A7C15ull;
struct IxSlot{
float min_x,max_x,min_y,max_y,min_z,max_z;
long long key;
/* The object is (*list)[pos]: a map node's vector stays where it is until its
   id is removed, which removes the slot first. */
const vector<MapObject>* list;
unsigned pos;
int id;
/* The grid level the slot is listed at in each set, -1 for big. */
signed char level_all,level_stair;
bool stair;
/* Not listed by register_object_to_chunks the usual way (outside the x limits,
   or cut off at its loop cap): such a slot is answered only where the legacy
   chunks list its id, as top_object_at would. */
bool irregular;
bool contains(float x,float y,float z)const{
return(x>=min_x&&x<=max_x&&y>=min_y&&y<=max_y&&z>=min_z&&z<=max_z);
}
};
/* An open-addressed table from bucket key to the bucket's first node. Keys are
   never taken out (an emptied bucket stays, empty), so a probe needs no
   tombstones. */
const unsigned IX_NIL=0xFFFFFFFFu;
struct IxGrid{
vector<unsigned long long> keys;
vector<unsigned> heads;
size_t used=0;
};
/* A bucket is a list of nodes from the set's one pool, descending by key, so a
   slot added after the others (the usual case) goes in at the head and a
   lookup walks from the highest key down; no bucket owns an allocation. */
struct IxNode{
unsigned slot,next;
};
struct IxSet{
IxGrid grids[IX_LEVELS];
vector<IxNode> nodes;
vector<unsigned> free_nodes;
vector<unsigned> big;
long long entries=0;
};
struct CellIndex{
vector<IxSlot> slots;
vector<unsigned> free_slots;
unordered_map<int,vector<unsigned>> by_id;
IxSet all,stairs;
vector<unsigned> irregular;
};
struct MapZone{
int id;
string text;
float min_x,max_x,min_y,max_y,min_z,max_z;
bool trackable;
};
struct MapSafeZone{
int id;
float min_x,max_x,min_y,max_y,min_z,max_z;
};
struct MapRestrictedZone{
int id;
float min_x,max_x,min_y,max_y,min_z,max_z;
vector<string>banned_items;
};
struct MapSurvivalZone{
int id;
float min_x,max_x,min_y,max_y,min_z,max_z;
int interval;
int min_val;
int max_val;
};
struct MapReplenishZone{
int id;
float min_x,max_x,min_y,max_y,min_z,max_z;
};
struct MapClimate{
int id;
float min_x,max_x,min_y,max_y,min_z,max_z;
float min_temp;
float max_temp;
bool is_interior;
int frame_index;
bool contains(float x,float y,float z)const{
return(x>=min_x&&x<=max_x&&y>=min_y&&y<=max_y&&z>=min_z&&z<=max_z);
}
};
struct MapFX{
int id;
string fx_type;
string params;
float min_x,max_x,min_y,max_y,min_z,max_z;
};
struct Node{
int x,y,z;
float g_cost,h_cost;
Node* parent;
float f_cost()const{return g_cost+h_cost;}
};
struct CompareNode{
bool operator()(Node* a,Node* b){return a->f_cost()>b->f_cost();}
};
class GameMapData{
public:
string name;
string owner;
string description;
string storage_data;
int open_hour;
int close_hour;
float center_x,center_y,center_z;
float world_min_x,world_min_y,world_min_z;
float world_max_x,world_max_y,world_max_z;
unordered_map<unsigned long long,vector<int>>chunks[TOTAL_FRAMES];
unordered_map<unsigned long long,vector<int>>climate_chunks[TOTAL_FRAMES];
int next_climate_index;
map<int,vector<MapObject>>objects;
map<int,vector<MapZone>>zones;
map<int,MapSafeZone>safe_zones;
map<int,MapRestrictedZone>restricted_zones;
map<int,vector<MapSurvivalZone>>thirst_zones;
map<int,vector<MapSurvivalZone>>hunger_zones;
map<int,vector<MapSurvivalZone>>health_zones;
map<int,vector<MapReplenishZone>>thirst_reset_zones;
map<int,vector<MapReplenishZone>>hunger_reset_zones;
map<int,MapFX>effects;
map<int,vector<MapClimate>>climates;
/* The cell index, null until map_index_enable. */
unique_ptr<CellIndex> index;
/* The layer world the map is joined to (map_layer_join), if any. */
string layer_world;
bool in_world;
GameMapData(string n):name(n),center_x(0),center_y(0),center_z(0),owner(""),description(""),storage_data(""),
open_hour(0),close_hour(24),next_climate_index(0),in_world(false),
world_min_x(MIN_COORD_LIMIT),world_min_y(MIN_COORD_LIMIT),world_min_z(MIN_COORD_LIMIT),
world_max_x(MAX_COORD_LIMIT),world_max_y(MAX_COORD_LIMIT),world_max_z(MAX_COORD_LIMIT){}
};
map<string,unique_ptr<GameMapData>>all_maps;
/* ============================================================
   CELL INDEX AND LAYER WORLDS: upkeep
   ============================================================ */
/* A cell coordinate clamped into int range; the grids are keyed by it, so a
   clamp only ever merges buckets (each slot is still tested by its box). */
static inline int ix_floor(float v){
if(v<-1073741824.0f)return -1073741824;
if(v>1073741823.0f)return 1073741823;
return (int)floorf(v);
}
/* 21 bits per axis; a key that wraps only shares a bucket, never loses one. The
   top bit is never set, so no key is IX_EMPTY. */
static inline unsigned long long ix_key(int bx,int by,int bz){
return ((unsigned long long)((unsigned)(bx+1048576)&0x1FFFFFu)<<42)|((unsigned long long)((unsigned)(by+1048576)&0x1FFFFFu)<<21)|(unsigned long long)((unsigned)(bz+1048576)&0x1FFFFFu);
}
static inline size_t ix_hash(unsigned long long key,size_t mask){
return (size_t)((key*IX_GOLD)>>32)&mask;
}
/* The first node of key's bucket, IX_NIL for none. */
static unsigned ix_head(const IxGrid& g,unsigned long long key){
if(g.used==0)return IX_NIL;
size_t mask=g.keys.size()-1;
size_t h=ix_hash(key,mask);
for(;;){
unsigned long long k=g.keys[h];
if(k==key)return g.heads[h];
if(k==IX_EMPTY)return IX_NIL;
h=(h+1)&mask;
}
}
/* The head of key's bucket, made when missing; the table doubles past half
   full. */
static unsigned& ix_head_ref(IxGrid& g,unsigned long long key){
if((g.used+1)*2>g.keys.size()){
size_t size=g.keys.empty()?64:g.keys.size()*2;
vector<unsigned long long> keys(size,IX_EMPTY);
vector<unsigned> heads(size,IX_NIL);
size_t mask=size-1;
for(size_t i=0;i<g.keys.size();i++){
if(g.keys[i]==IX_EMPTY)continue;
size_t h=ix_hash(g.keys[i],mask);
while(keys[h]!=IX_EMPTY)h=(h+1)&mask;
keys[h]=g.keys[i];
heads[h]=g.heads[i];
}
g.keys.swap(keys);
g.heads.swap(heads);
}
size_t mask=g.keys.size()-1;
size_t h=ix_hash(key,mask);
for(;;){
unsigned long long k=g.keys[h];
if(k==key)return g.heads[h];
if(k==IX_EMPTY)break;
h=(h+1)&mask;
}
g.keys[h]=key;
g.used++;
return g.heads[h];
}
/* Links slot s into the bucket at head, keeping it descending by key. The
   node is taken first, so no pointer into the pool outlives a growth. */
static void ix_link(IxSet& set,unsigned& head,const vector<IxSlot>& slots,unsigned s){
unsigned n;
if(!set.free_nodes.empty()){
n=set.free_nodes.back();
set.free_nodes.pop_back();
}else{
n=(unsigned)set.nodes.size();
set.nodes.push_back(IxNode());
}
long long key=slots[s].key;
unsigned* at=&head;
while(*at!=IX_NIL&&slots[set.nodes[*at].slot].key>key)at=&set.nodes[*at].next;
set.nodes[n].slot=s;
set.nodes[n].next=*at;
*at=n;
}
static void ix_unlink(IxSet& set,unsigned& head,unsigned s){
unsigned* at=&head;
while(*at!=IX_NIL){
unsigned n=*at;
if(set.nodes[n].slot==s){
*at=set.nodes[n].next;
set.free_nodes.push_back(n);
return;
}
at=&set.nodes[n].next;
}
}
/* Ascending by key (big and the irregular list); slots are mostly added in
   key order, so the scan from the end usually stops at once. */
static void ix_insert_sorted(vector<unsigned>& v,const vector<IxSlot>& slots,unsigned s){
long long key=slots[s].key;
size_t i=v.size();
while(i>0&&slots[v[i-1]].key>key)i--;
v.insert(v.begin()+i,s);
}
static void ix_erase(vector<unsigned>& v,unsigned s){
for(size_t i=v.size();i>0;i--){
if(v[i-1]==s){v.erase(v.begin()+(i-1));return;}
}
}
struct IxRange{
int x0,x1,y0,y1,z0,z1;
long long count;
};
/* The buckets slot s meets at grid level l; count is 0 for an inverted box,
   which holds no point and is listed nowhere. */
static IxRange ix_range(const IxSlot& s,int l){
int sxy=IX_SHIFT_XY[l],sz=IX_SHIFT_Z[l];
IxRange r={ix_floor(s.min_x)>>sxy,ix_floor(s.max_x)>>sxy,ix_floor(s.min_y)>>sxy,ix_floor(s.max_y)>>sxy,ix_floor(s.min_z)>>sz,ix_floor(s.max_z)>>sz,0};
long long nx=(long long)r.x1-r.x0+1,ny=(long long)r.y1-r.y0+1,nz=(long long)r.z1-r.z0+1;
if(nx<=0||ny<=0||nz<=0)return r;
/* Capped so the product cannot overflow; anything past the spread is only
   ever compared against it. */
if(nx>IX_SPREAD+1)nx=IX_SPREAD+1;
if(ny>IX_SPREAD+1)ny=IX_SPREAD+1;
if(nz>IX_SPREAD+1)nz=IX_SPREAD+1;
r.count=nx*ny*nz;
return r;
}
/* Lists slot s in set at the finest level that takes it; returns that level,
   -1 for big. */
static signed char ix_set_add(IxSet& set,const vector<IxSlot>& slots,unsigned s){
const IxSlot& o=slots[s];
for(int l=0;l<IX_LEVELS;l++){
IxRange r=ix_range(o,l);
if(r.count==0)return (signed char)l;
if(r.count>IX_SPREAD||set.entries+r.count>IX_BUDGET)continue;
IxGrid& g=set.grids[l];
for(int x=r.x0;x<=r.x1;x++)for(int y=r.y0;y<=r.y1;y++)for(int z=r.z0;z<=r.z1;z++)ix_link(set,ix_head_ref(g,ix_key(x,y,z)),slots,s);
set.entries+=r.count;
return (signed char)l;
}
ix_insert_sorted(set.big,slots,s);
return -1;
}
static void ix_set_remove(IxSet& set,const vector<IxSlot>& slots,unsigned s,signed char level){
const IxSlot& o=slots[s];
if(level<0){
ix_erase(set.big,s);
return;
}
IxRange r=ix_range(o,level);
if(r.count==0)return;
IxGrid& g=set.grids[level];
for(int x=r.x0;x<=r.x1;x++)for(int y=r.y0;y<=r.y1;y++)for(int z=r.z0;z<=r.z1;z++)ix_unlink(set,ix_head_ref(g,ix_key(x,y,z)),s);
set.entries-=r.count;
}
/* Whether register_object_to_chunks lists o the usual way: in every chunk of
   its frame its box meets. It skips an object outside the x limits and stops
   after max_loops chunks; a box that is not finite, or too large for int
   chunk numbers, is left to the legacy listing as well. */
static bool ix_irregular(const MapObject& o){
if(o.min_x<MIN_COORD_LIMIT||o.max_x>MAX_COORD_LIMIT)return true;
const float lim=1.0e9f;
const float v[6]={o.min_x,o.max_x,o.min_y,o.max_y,o.min_z,o.max_z};
for(int i=0;i<6;i++){
if(!(v[i]>=-lim&&v[i]<=lim))return true;
}
int f=get_appropriate_frame_index(o.min_x,o.max_x,o.min_y,o.max_y,o.min_z,o.max_z);
float size=(float)FRAME_SIZES[f];
long long nx=(long long)floor(o.max_x/size)-(long long)floor(o.min_x/size)+1;
long long ny=(long long)floor(o.max_y/size)-(long long)floor(o.min_y/size)+1;
long long nz=(long long)floor(o.max_z/size)-(long long)floor(o.min_z/size)+1;
if(nx<=0||ny<=0||nz<=0)return false;
return nx*ny*nz>100000;
}
/* Indexes object pos of id, just added (or already there when the index is
   made). */
static void ix_add_at(GameMapData* m,int id,const vector<MapObject>& list,unsigned pos){
CellIndex* ix=m->index.get();
const MapObject& o=list[pos];
unsigned s;
if(!ix->free_slots.empty()){
s=ix->free_slots.back();
ix->free_slots.pop_back();
}else{
s=(unsigned)ix->slots.size();
ix->slots.emplace_back();
}
IxSlot& d=ix->slots[s];
d.min_x=o.min_x;d.max_x=o.max_x;
d.min_y=o.min_y;d.max_y=o.max_y;
d.min_z=o.min_z;d.max_z=o.max_z;
d.key=(long long)id*4294967296LL+(long long)pos;
d.list=&list;
d.pos=pos;
d.id=id;
d.stair=o.stair;
d.irregular=ix_irregular(o);
d.level_all=-1;
d.level_stair=-1;
ix->by_id[id].push_back(s);
if(d.irregular){
ix->irregular.push_back(s);
return;
}
d.level_all=ix_set_add(ix->all,ix->slots,s);
if(d.stair)d.level_stair=ix_set_add(ix->stairs,ix->slots,s);
}
/* The hook of map_add_tile and map_add_wall: the object just pushed under id. */
static void ix_added(GameMapData* m,int id){
if(!m->index)return;
auto it=m->objects.find(id);
if(it==m->objects.end()||it->second.empty())return;
ix_add_at(m,id,it->second,(unsigned)it->second.size()-1);
}
/* The hook of map_remove_tile_from_id, before the id's objects go. */
static void ix_removed(GameMapData* m,int id){
CellIndex* ix=m->index.get();
if(ix==nullptr)return;
auto it=ix->by_id.find(id);
if(it==ix->by_id.end())return;
for(unsigned s:it->second){
IxSlot& d=ix->slots[s];
if(d.irregular)ix_erase(ix->irregular,s);
else{
ix_set_remove(ix->all,ix->slots,s,d.level_all);
if(d.stair)ix_set_remove(ix->stairs,ix->slots,s,d.level_stair);
}
d.list=nullptr;
ix->free_slots.push_back(s);
}
ix->by_id.erase(it);
}
/* A layer world (map_layer_join): maps answered together by rank, the
   highest-ranked one whose box holds a point and whose top object there is not
   a pass mark answering it. pass_type is a type that answers nothing in its
   map (the point goes on to the maps below); a type that starts with
   fallback_prefix does the same, and the rest of it is the answer when no map
   below answers. Both are off while empty.
   Assumptions: like the rest of the plugin, the index and the worlds are not
   synchronised, so every map_* call comes from the one script thread. A
   world's order is the rank and sub given at the last map_layer_join; a caller
   that ranks its maps anew joins them again. Id INT_MIN is never answered by
   the index, as top_object_at never answers it (its best id starts there). */
struct WorldLayer{
GameMapData* m;
int rank,sub;
float min_x,max_x,min_y,max_y,min_z,max_z;
};
struct LayerWorld{
vector<WorldLayer> layers;
string pass_type,fallback_prefix;
};
static unordered_map<string,LayerWorld> g_worlds;
/* Takes m out of its world; map_delete and map_reset_system call it, so a world
   never holds a deleted map. */
static void world_leave(GameMapData* m){
if(!m->in_world)return;
auto it=g_worlds.find(m->layer_world);
if(it!=g_worlds.end()){
vector<WorldLayer>& v=it->second.layers;
for(size_t i=0;i<v.size();i++){
if(v[i].m==m){v.erase(v.begin()+i);break;}
}
}
m->in_world=false;
m->layer_world.clear();
}
void register_object_to_chunks(GameMapData* m,MapObject& obj){
if(obj.min_x<MIN_COORD_LIMIT||obj.max_x>MAX_COORD_LIMIT)return;
int f_idx=get_appropriate_frame_index(obj.min_x,obj.max_x,obj.min_y,obj.max_y,obj.min_z,obj.max_z);
obj.frame_index=f_idx;
int size=FRAME_SIZES[f_idx];
if(size<=0)size=32;
int start_cx=floor(obj.min_x/size);
int end_cx=floor(obj.max_x/size);
int start_cy=floor(obj.min_y/size);
int end_cy=floor(obj.max_y/size);
int start_cz=floor(obj.min_z/size);
int end_cz=floor(obj.max_z/size);
long long loop_count=0;
long long max_loops=100000;
for(int x=start_cx;x<=end_cx;x++){
for(int y=start_cy;y<=end_cy;y++){
for(int z=start_cz;z<=end_cz;z++){
loop_count++;
if(loop_count>max_loops)return;
int cx=x;int cy=y;int cz=z;
unsigned long long ux=(long long)cx+HASH_OFFSET;
unsigned long long uy=(long long)cy+HASH_OFFSET;
unsigned long long uz=(long long)cz+HASH_OFFSET;
unsigned long long key=(ux<<42)|(uy<<21)|uz;
m->chunks[f_idx][key].push_back(obj.id);
}
}
}
}
void unregister_object_from_chunks(GameMapData* m,const MapObject& obj){
if(obj.min_x<MIN_COORD_LIMIT||obj.max_x>MAX_COORD_LIMIT)return;
int f_idx=obj.frame_index;
if(f_idx<0||f_idx>=TOTAL_FRAMES)return;
int size=FRAME_SIZES[f_idx];
if(size<=0)size=32;
int start_cx=floor(obj.min_x/size);
int end_cx=floor(obj.max_x/size);
int start_cy=floor(obj.min_y/size);
int end_cy=floor(obj.max_y/size);
int start_cz=floor(obj.min_z/size);
int end_cz=floor(obj.max_z/size);
/* The same cap and order as register_object_to_chunks, so exactly the chunks
   it listed are visited (a cut-off giant costs what its registration did). */
long long loop_count=0;
long long max_loops=100000;
for(int x=start_cx;x<=end_cx;x++){
for(int y=start_cy;y<=end_cy;y++){
for(int z=start_cz;z<=end_cz;z++){
loop_count++;
if(loop_count>max_loops)return;
int cx=x;int cy=y;int cz=z;
unsigned long long ux=(long long)cx+HASH_OFFSET;
unsigned long long uy=(long long)cy+HASH_OFFSET;
unsigned long long uz=(long long)cz+HASH_OFFSET;
unsigned long long key=(ux<<42)|(uy<<21)|uz;
if(m->chunks[f_idx].find(key)!=m->chunks[f_idx].end()){
auto& vec=m->chunks[f_idx][key];
vec.erase(remove(vec.begin(),vec.end(),obj.id),vec.end());
if(vec.empty())m->chunks[f_idx].erase(key);
}
}
}
}
}
void register_climate_to_chunks(GameMapData* m,MapClimate& cl){
if(cl.min_x<MIN_COORD_LIMIT||cl.max_x>MAX_COORD_LIMIT)return;
int f_idx=get_appropriate_frame_index(cl.min_x,cl.max_x,cl.min_y,cl.max_y,cl.min_z,cl.max_z);
cl.frame_index=f_idx;
int size=FRAME_SIZES[f_idx];
if(size<=0)size=32;
int start_cx=floor(cl.min_x/size);
int end_cx=floor(cl.max_x/size);
int start_cy=floor(cl.min_y/size);
int end_cy=floor(cl.max_y/size);
int start_cz=floor(cl.min_z/size);
int end_cz=floor(cl.max_z/size);
long long loop_count=0;
long long max_loops=100000;
for(int x=start_cx;x<=end_cx;x++){
for(int y=start_cy;y<=end_cy;y++){
for(int z=start_cz;z<=end_cz;z++){
loop_count++;
if(loop_count>max_loops)return;
unsigned long long ux=(long long)x+HASH_OFFSET;
unsigned long long uy=(long long)y+HASH_OFFSET;
unsigned long long uz=(long long)z+HASH_OFFSET;
unsigned long long key=(ux<<42)|(uy<<21)|uz;
m->climate_chunks[f_idx][key].push_back(cl.id);
}
}
}
}
void unregister_climate_from_chunks(GameMapData* m,const MapClimate& cl){
if(cl.min_x<MIN_COORD_LIMIT||cl.max_x>MAX_COORD_LIMIT)return;
int f_idx=cl.frame_index;
if(f_idx<0||f_idx>=TOTAL_FRAMES)return;
int size=FRAME_SIZES[f_idx];
if(size<=0)size=32;
int start_cx=floor(cl.min_x/size);
int end_cx=floor(cl.max_x/size);
int start_cy=floor(cl.min_y/size);
int end_cy=floor(cl.max_y/size);
int start_cz=floor(cl.min_z/size);
int end_cz=floor(cl.max_z/size);
for(int x=start_cx;x<=end_cx;x++){
for(int y=start_cy;y<=end_cy;y++){
for(int z=start_cz;z<=end_cz;z++){
unsigned long long ux=(long long)x+HASH_OFFSET;
unsigned long long uy=(long long)y+HASH_OFFSET;
unsigned long long uz=(long long)z+HASH_OFFSET;
unsigned long long key=(ux<<42)|(uy<<21)|uz;
if(m->climate_chunks[f_idx].find(key)!=m->climate_chunks[f_idx].end()){
auto& vec=m->climate_chunks[f_idx][key];
vec.erase(remove(vec.begin(),vec.end(),cl.id),vec.end());
if(vec.empty())m->climate_chunks[f_idx].erase(key);
}
}
}
}
}
map<string,int>parse_rules(string rules){
map<string,int>costs;
stringstream ss(rules);
string segment;
while(getline(ss,segment,';')){
stringstream ss2(segment);
string type,cost_str;
if(getline(ss2,type,':')&&getline(ss2,cost_str)){
costs[type]=stoi(cost_str);
}
}
return costs;
}
float get_dist(float x1,float y1,float z1,float x2,float y2,float z2){
return sqrt(pow(x2-x1,2)+pow(y2-y1,2)+pow(z2-z1,2));
}
void map_create(string name){
if(all_maps.find(name)==all_maps.end()){
all_maps[name]=make_unique<GameMapData>(name);
}
}
bool map_delete(string name){
if(all_maps.find(name)!=all_maps.end()){
world_leave(all_maps[name].get());
all_maps.erase(name);
return true;
}
return false;
}
void map_reset_system(){
/* Every world goes, pass marks with it: no map it held survives. */
g_worlds.clear();
all_maps.clear();
}
void map_set_center(string mapName,float x,float y,float z){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->center_x=x;
all_maps[mapName]->center_y=y;
all_maps[mapName]->center_z=z;
}
}
float map_get_center_x(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->center_x;
}
return 0.0f;
}
float map_get_center_y(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->center_y;
}
return 0.0f;
}
float map_get_center_z(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->center_z;
}
return 0.0f;
}
void map_set_owner(string mapName,string owner){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->owner=owner;
}
}
string map_get_owner(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->owner;
}
return "";
}
bool map_exists(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return true;
}
return false;
}
void map_set_description(string mapName,string desc){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->description=desc;
}
}
string map_get_description(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->description;
}
return "";
}
void map_set_storage(string mapName,string data){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->storage_data=data;
}
}
string map_get_storage(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->storage_data;
}
return "";
}
void map_set_hours(string mapName,int open,int close){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->open_hour=open;
all_maps[mapName]->close_hour=close;
}
}
int map_get_open_hour(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->open_hour;
}
return 0;
}
int map_get_close_hour(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->close_hour;
}
return 24;
}
MapVector3 map_get_min_value(string mapName){
MapVector3 v={0,0,0};
if(all_maps.find(mapName)!=all_maps.end()){
GameMapData* m=all_maps[mapName].get();
v.x=m->world_min_x;
v.y=m->world_min_y;
v.z=m->world_min_z;
}
return v;
}
MapVector3 map_get_max_value(string mapName){
MapVector3 v={0,0,0};
if(all_maps.find(mapName)!=all_maps.end()){
GameMapData* m=all_maps[mapName].get();
v.x=m->world_max_x;
v.y=m->world_max_y;
v.z=m->world_max_z;
}
return v;
}
string map_get_all_map_names(string delimiter){
string result="";
bool first=true;
for(auto const&[name,data]:all_maps){
if(!first)result+=delimiter;
result+=name;
first=false;
}
return result;
}
void map_add_tile(string mapName,float minx,float maxx,float miny,float maxy,float minz,float maxz,string type,int id,bool trackable,bool stair){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
MapObject obj;
obj.id=id;
obj.type=type;
obj.min_x=minx;obj.max_x=maxx;
obj.min_y=miny;obj.max_y=maxy;
obj.min_z=minz;obj.max_z=maxz;
obj.trackable=trackable;
obj.stair=stair;
obj.is_wall=false;
m->objects[id].push_back(obj);
/* The stored copy is registered, so it keeps the frame unregister needs. */
register_object_to_chunks(m,m->objects[id].back());
ix_added(m,id);
}
void map_add_wall(string mapName,float minx,float maxx,float miny,float maxy,float minz,float maxz,string type,int id){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
MapObject obj;
obj.id=id;
obj.type=type;
obj.min_x=minx;obj.max_x=maxx;
obj.min_y=miny;obj.max_y=maxy;
obj.min_z=minz;obj.max_z=maxz;
obj.trackable=false;
obj.stair=false;
obj.is_wall=true;
m->objects[id].push_back(obj);
register_object_to_chunks(m,m->objects[id].back());
ix_added(m,id);
}
void map_remove_tile_from_id(string mapName,int id){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
if(m->objects.find(id)==m->objects.end())return;
vector<MapObject>& targets=m->objects[id];
for(const auto& obj:targets){
unregister_object_from_chunks(m,obj);
}
ix_removed(m,id);
m->objects.erase(id);
}
/* ============================================================
   OCCLUSION PATH WALK - see the commit message for why it lives here
   ============================================================ */

/* The tile at a point in ONE map, as a pointer so a walk pays no allocation
   per cell. map_get_tile_at below returns a copy for the script; this is the
   same lookup without it. */
/* The map is taken as a POINTER, not a name: looking it up by string per cell
   cost more than the spatial hash it was looking up. See the commit message -
   85 cells went from 157 us to what the hash actually costs. */
static const string* occ_tile_in(GameMapData* m,float x,float y,float z){
if(m==nullptr)return nullptr;
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return nullptr;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
auto it=m->chunks[i].find(chunkKey);
if(it==m->chunks[i].end())continue;
vector<int>& ids=it->second;
for(int k=(int)ids.size()-1;k>=0;k--){
int id=ids[k];
auto oit=m->objects.find(id);
if(oit==m->objects.end())continue;
vector<MapObject>& list=oit->second;
for(int j=(int)list.size()-1;j>=0;j--){
if(list[j].contains(x,y,z))return &list[j].type;
}
}
}
return nullptr;
}

static GameMapData* occ_map_ptr(const string& mapName){
auto it=all_maps.find(mapName);
return (it==all_maps.end())?nullptr:it->second.get();
}

/* The script's area list, mirrored. Only what tile resolution needs - the
   script keeps the rest. */
struct OccArea{
string world,plugin_map;
float minx,maxx,miny,maxy,minz,maxz;
float ox,oy,oz;
int priority;
bool split,passthrough;
};
static vector<OccArea> g_occ_areas;
static unordered_map<string,double> g_occ_weights;
/* Charged when the path CROSSES into or out of this type, rather than per unit
   of it. See the commit message: water carries sound well and it is the
   air-water interface that muffles, so charging the interface by length made
   every submerged sound saturate. */
static unordered_map<string,double> g_occ_boundary;

static void map_occ_clear_areas(){g_occ_areas.clear();}
static void map_occ_add_area(string world,string plugin_map,
float minx,float maxx,float miny,float maxy,float minz,float maxz,
float ox,float oy,float oz,int priority,bool split,bool passthrough){
OccArea a;
a.world=world;a.plugin_map=plugin_map;
a.minx=minx;a.maxx=maxx;a.miny=miny;a.maxy=maxy;a.minz=minz;a.maxz=maxz;
a.ox=ox;a.oy=oy;a.oz=oz;
a.priority=priority;a.split=split;a.passthrough=passthrough;
g_occ_areas.push_back(a);
}
static void map_occ_clear_weights(){g_occ_weights.clear();g_occ_boundary.clear();}
static void map_occ_boundary(string type,double oct){
if(!type.empty())g_occ_boundary[type]=oct;
}
static double occ_boundary_of(const string* t){
if(t==nullptr)return 0.0;
auto it=g_occ_boundary.find(*t);
return (it==g_occ_boundary.end())?0.0:it->second;
}
static void map_occ_weight(string type,double w){
if(!type.empty())g_occ_weights[type]=w;
}
static int map_occ_area_count(){return (int)g_occ_areas.size();}

/* submap_at: the highest-priority area containing the point, strictly below
   the priority handed in. Mirrors submap.nvgt:112. */
static const OccArea* occ_area_at(const string& world,float x,float y,float z,int below){
const OccArea* best=nullptr;
for(size_t i=0;i<g_occ_areas.size();i++){
const OccArea& a=g_occ_areas[i];
if(a.world!=world)continue;
if(x<a.minx||x>a.maxx)continue;
if(y<a.miny||y>a.maxy)continue;
if(z<a.minz||z>a.maxz)continue;
if(a.priority>=below)continue;
if(best==nullptr||a.priority>best->priority)best=&a;
}
return best;
}

/* The script's get_tile_at, cell by cell (platform.nvgt:11). The layer descent
   runs for "" and "blank" only; "air" STOPS it, exactly as the script's note
   says, because air is a real tile rather than an absence. */
/* Everything a walk needs that does not change from cell to cell. Built once
   per query, because the first version rebuilt the shell's NAME and re-looked
   up every map by string on every cell. */
struct OccCtx{
const string* world;
GameMapData* world_map;
GameMapData* shell_map;
vector<GameMapData*> area_maps;   /* parallel to g_occ_areas, lazily filled */
vector<char> area_done;
};

static void occ_ctx_init(OccCtx& c,const string& world){
c.world=&world;
c.world_map=occ_map_ptr(world);
c.shell_map=occ_map_ptr("shell_"+world);
c.area_maps.assign(g_occ_areas.size(),nullptr);
c.area_done.assign(g_occ_areas.size(),0);
}

static GameMapData* occ_area_map(OccCtx& c,size_t idx){
if(!c.area_done[idx]){
c.area_maps[idx]=occ_map_ptr(g_occ_areas[idx].plugin_map);
c.area_done[idx]=1;
}
return c.area_maps[idx];
}

static const OccArea* occ_area_at_idx(const string& world,float x,float y,float z,
int below,size_t& out_idx){
const OccArea* best=nullptr;
for(size_t i=0;i<g_occ_areas.size();i++){
const OccArea& a=g_occ_areas[i];
if(a.world!=world)continue;
if(x<a.minx||x>a.maxx)continue;
if(y<a.miny||y>a.maxy)continue;
if(z<a.minz||z>a.maxz)continue;
if(a.priority>=below)continue;
if(best==nullptr||a.priority>best->priority){best=&a;out_idx=i;}
}
return best;
}

static const string* occ_resolve(OccCtx& c,float x,float y,float z){
int below=2147483647;
for(int guard=0;guard<16;guard++){
size_t idx=0;
const OccArea* s=occ_area_at_idx(*c.world,x,y,z,below,idx);
if(s==nullptr){
/* unsplit_map(world) is the world itself, then its shell. */
const string* t=occ_tile_in(c.world_map,x,y,z);
if(t!=nullptr&&!t->empty()&&*t!="blank")return t;
return occ_tile_in(c.shell_map,x,y,z);
}
const string* t=s->split
? occ_tile_in(occ_area_map(c,idx),x-s->ox,y-s->oy,z-s->oz)
: occ_tile_in(c.world_map,x,y,z);
if(s->passthrough&&(t==nullptr||t->empty()||*t=="blank")){
below=s->priority;
continue;
}
return t;
}
return nullptr;
}

/* Amanatides-Woo: every cell the segment touches, with the exact length spent
   inside each one. Length is what makes thickness behave - a 45 degree
   crossing of a one unit slab costs 1.41 and not 2. */
static double map_occlusion_amount(string world,double x1,double y1,double z1,
double x2,double y2,double z2){
if(g_occ_weights.empty()&&g_occ_boundary.empty())return 0.0;
OccCtx ctx;
occ_ctx_init(ctx,world);
double dx=x2-x1,dy=y2-y1,dz=z2-z1;
double len=sqrt(dx*dx+dy*dy+dz*dz);
if(!(len>1e-6))return 0.0;
dx/=len;dy/=len;dz/=len;
int cx=(int)floor(x1),cy=(int)floor(y1),cz=(int)floor(z1);
const int ex=(int)floor(x2),ey=(int)floor(y2),ez=(int)floor(z2);
const int sx=(dx>0)?1:((dx<0)?-1:0);
const int sy=(dy>0)?1:((dy<0)?-1:0);
const int sz=(dz>0)?1:((dz<0)?-1:0);
const double BIG=1e30;
double tmx=(sx==0)?BIG:(((sx>0)?(cx+1-x1):(x1-cx))/fabs(dx));
double tmy=(sy==0)?BIG:(((sy>0)?(cy+1-y1):(y1-cy))/fabs(dy));
double tmz=(sz==0)?BIG:(((sz>0)?(cz+1-z1):(z1-cz))/fabs(dz));
const double tdx=(sx==0)?BIG:1.0/fabs(dx);
const double tdy=(sy==0)?BIG:1.0/fabs(dy);
const double tdz=(sz==0)?BIG:1.0/fabs(dz);
double t=0.0,toplam=0.0;
/* The previous cell's type, for spotting a crossing. ilk stays true through
   the first cell so a listener already standing in a medium is not charged for
   an interface it is not on - the case that saturated every submerged sound. */
const string* onceki=nullptr;
bool ilk=true;
for(int guard=0;guard<4096;guard++){
double tnext=tmx;
if(tmy<tnext)tnext=tmy;
if(tmz<tnext)tnext=tmz;
if(tnext>len)tnext=len;
const double boy=tnext-t;
if(boy>0.0){
/* The cell is sampled at its CENTRE rather than at the entry point: an
entry sits exactly on a face, where a closed-bounds containment test
would claim both neighbouring cells. */
/* THE CELL'S OWN COORDINATE, not its centre.
   MapObject::contains is closed (x>=min_x && x<=max_x) and the map writes a
   one-tile wall as min==max -- wall:10:480:10:10:0:5:wallfence is a real
   record -- so a centre sample can never be inside one. Every one-tile wall
   was therefore invisible here while get_tile_at, is_wall_at and the door
   system all read it, because they ask by integer point. Measured: the same
   place read "wallstone" from get_tile_at and 0.0 from this walk.
   Asking by cell index also reads the data's semantics right: the ranges are
   inclusive integer cells, so 10..10 is one cell and 17..18 is two. And it
   cannot double count, because occ_tile_in LOOKS UP one type per cell rather
   than accumulating over boxes. */
const string* tip=occ_resolve(ctx,(float)cx,(float)cy,(float)cz);
if(tip!=nullptr){
auto wit=g_occ_weights.find(*tip);
if(wit!=g_occ_weights.end())toplam+=wit->second*boy;
}
/* A crossing, charged at the higher of the two sides so the interface costs
the same whichever way it is travelled and is counted once. A type compares by
VALUE rather than by pointer: the same type in two different map objects is
still the same material. */
if(!ilk){
const bool degisti=(onceki==nullptr)!=(tip==nullptr)
||(onceki!=nullptr&&tip!=nullptr&&*onceki!=*tip);
if(degisti){
const double a=occ_boundary_of(onceki),b=occ_boundary_of(tip);
toplam+=(a>b)?a:b;
}
}
onceki=tip;
ilk=false;
}
if(tnext>=len)break;
if(cx==ex&&cy==ey&&cz==ez)break;
t=tnext;
if(tmx<=tmy&&tmx<=tmz){cx+=sx;tmx+=tdx;}
else if(tmy<=tmz){cy+=sy;tmy+=tdy;}
else{cz+=sz;tmz+=tdz;}
}
return toplam;
}

string map_get_tile_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return"";
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->chunks[i].find(chunkKey)!=m->chunks[i].end()){
vector<int>& ids=m->chunks[i][chunkKey];
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->objects.count(id)){
vector<MapObject>& list=m->objects[id];
for(int j=list.size()-1;j>=0;j--){
const auto& obj=list[j];
if(obj.contains(x,y,z)){
return obj.type;
}
}
}
}
}
}
return"";
}
/* Legacy HVR semantics: when objects overlap, the one added LAST wins, no
matter which spatial frame it lives in. map_get_tile_at checks the smallest
frame first, so a later object of 256+ on any axis loses to an earlier smaller
one; HVR maps rely on later lines (walls over floors, doors in walls)
overriding earlier ones. Callers give each line an increasing id, so the
highest id is the last line. */
static const MapObject* top_object_at(GameMapData* m,float x,float y,float z){
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return nullptr;
int best_id=INT_MIN;
const MapObject* best=nullptr;
for(int i=0;i<TOTAL_FRAMES;i++){
auto ck=m->chunks[i].find(get_chunk_hash(x,y,z,FRAME_SIZES[i]));
if(ck==m->chunks[i].end())continue;
for(int id:ck->second){
if(id<=best_id)continue;
auto ob=m->objects.find(id);
if(ob==m->objects.end())continue;
const vector<MapObject>& list=ob->second;
for(int j=(int)list.size()-1;j>=0;j--){
if(list[j].contains(x,y,z)){best_id=id;best=&list[j];break;}
}
}
}
return best;
}
string map_get_top_tile_at(string mapName,float x,float y,float z){
auto mit=all_maps.find(mapName);
if(mit==all_maps.end())return"";
const MapObject* best=top_object_at(mit->second.get(),x,y,z);
return best?best->type:"";
}
/* Wall test with the same highest-id-wins rule as map_get_top_tile_at, so a
later floor or door over a wall stays passable. */
bool map_is_top_wall_at(string mapName,float x,float y,float z){
auto mit=all_maps.find(mapName);
if(mit==all_maps.end())return false;
const MapObject* best=top_object_at(mit->second.get(),x,y,z);
return best&&best->is_wall;
}
/* Chunks index ids only, so flipping is_wall in place needs no re-registration. */
bool map_set_wall_by_id(string mapName,int id,bool wall){
auto mit=all_maps.find(mapName);
if(mit==all_maps.end())return false;
auto ob=mit->second->objects.find(id);
if(ob==mit->second->objects.end())return false;
for(auto& obj:ob->second)obj.is_wall=wall;
return true;
}
string map_get_tile_index_from_id(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
GameMapData* m=all_maps[mapName].get();
if(m->objects.count(id)){
vector<MapObject>& list=m->objects[id];
if(list.empty())return"";
float min_x=list[0].min_x,max_x=list[0].max_x;
float min_y=list[0].min_y,max_y=list[0].max_y;
float min_z=list[0].min_z,max_z=list[0].max_z;
for(size_t i=1;i<list.size();i++){
if(list[i].min_x<min_x)min_x=list[i].min_x;
if(list[i].max_x>max_x)max_x=list[i].max_x;
if(list[i].min_y<min_y)min_y=list[i].min_y;
if(list[i].max_y>max_y)max_y=list[i].max_y;
if(list[i].min_z<min_z)min_z=list[i].min_z;
if(list[i].max_z>max_z)max_z=list[i].max_z;
}
return to_string(min_x)+":"+to_string(max_x)+":"+
to_string(min_y)+":"+to_string(max_y)+":"+
to_string(min_z)+":"+to_string(max_z);
}
}
return"";
}
string map_get_tile_list(string mapName,float px,float py,float pz,int distance,string parse_char){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
string result="";
bool first=true;
for(auto const&[id,objList]:m->objects){
for(const auto& obj:objList){
float dist=get_dist(px,py,pz,obj.min_x,obj.min_y,obj.min_z);
if(dist<=distance){
if(!first)result+="|";
result+=obj.type+parse_char+
to_string((int)obj.min_x)+parse_char+to_string((int)obj.max_x)+parse_char+
to_string((int)obj.min_y)+parse_char+to_string((int)obj.max_y)+parse_char+
to_string((int)obj.min_z)+parse_char+to_string((int)obj.max_z)+parse_char+
to_string(obj.id);
first=false;
}
}
}
return result;
}
bool map_is_stair(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return false;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->chunks[i].find(chunkKey)!=m->chunks[i].end()){
vector<int>& ids=m->chunks[i][chunkKey];
for(int id:ids){
if(m->objects.count(id)){
for(const auto& obj:m->objects[id]){
if(obj.contains(x,y,z)&&obj.stair)return true;
}
}
}
}
}
return false;
}
/* respect_override=false (VARSAYILAN, eski davranis): hucreyi ORTEN herhangi bir
duvar kutusu varsa true. Ayni hucrede zemin ile duvar ust uste olabilir ve zemin
once eslesirse duvar kacirilirdi, o yuzden ilk eslesmede durmuyoruz.

respect_override=true: map_get_tile_at ile AYNI sirayi kullanir (son kayit
kazanir) ve yalniz KAZANAN nesne duvarsa true doner. Ustune sonradan zemin
yazilmis bir duvar boylece gecilebilir kalir -- City of Division'da bu sart:
merdivenler kocaman duvar kutularinin ICINDEN geciyor (main.txt satir 141 vs
163) ve orijinal oyunda sonraki spawn_platform oncekini eziyor (map.py:141). */
bool map_is_wall_at(string mapName,float x,float y,float z,bool respect_override){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return false;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->chunks[i].find(chunkKey)!=m->chunks[i].end()){
vector<int>& ids=m->chunks[i][chunkKey];
if(respect_override){
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->objects.count(id)){
vector<MapObject>& list=m->objects[id];
for(int j=list.size()-1;j>=0;j--){
const auto& obj=list[j];
if(obj.contains(x,y,z))return obj.is_wall;
}
}
}
continue;
}
for(int id:ids){
if(m->objects.count(id)){
for(const auto& obj:m->objects[id]){
if(obj.contains(x,y,z)&&obj.is_wall)return true;
}
}
}
}
}
return false;
}
void map_add_zone(string mapName,float minx,float maxx,float miny,float maxy,float minz,float maxz,int id,string text,bool trackable){
if(all_maps.find(mapName)!=all_maps.end()){
MapZone z={id,text,minx,maxx,miny,maxy,minz,maxz,trackable};
all_maps[mapName]->zones[id].push_back(z);
}
}
void map_remove_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->zones.erase(id);
}
}
string map_get_zone_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
for(auto it=m->zones.rbegin();it!=m->zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&
y>=z_obj.min_y&&y<=z_obj.max_y&&
z>=z_obj.min_z&&z<=z_obj.max_z){
return z_obj.text;
}
}
}
return"";
}
string map_get_zone_list(string mapName){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
string result="";
bool first=true;
for(auto const&[id,zoneList]:m->zones){
for(const auto& z:zoneList){
if(!first)result+="|";
result+=z.text+":"+
to_string((int)z.min_x)+":"+to_string((int)z.max_x)+":"+
to_string((int)z.min_y)+":"+to_string((int)z.max_y)+":"+
to_string((int)z.min_z)+":"+to_string((int)z.max_z)+":"+
to_string(z.id);
first=false;
}
}
return result;
}
static double distance_to_zone_3d(double px,double py,double pz,float minx,float maxx,float miny,float maxy,float minz,float maxz){
double tx=px,ty=py,tz=pz;
if(px<minx)tx=minx;
else if(px>maxx)tx=maxx;
if(py<miny)ty=miny;
else if(py>maxy)ty=maxy;
if(pz<minz)tz=minz;
else if(pz>maxz)tz=maxz;
double dx=px-tx,dy=py-ty,dz=pz-tz;
return sqrt(dx*dx+dy*dy+dz*dz);
}
CScriptArray* map_get_zone_list_nearby(string mapName,double px,double py,double pz,double distance){
asIScriptContext* ctx=asGetActiveContext();
asIScriptEngine* engine=ctx->GetEngine();
asITypeInfo* arrayType=engine->GetTypeInfoByDecl("array<string>");
if(all_maps.find(mapName)==all_maps.end())return CScriptArray::Create(arrayType,(asUINT)0);
GameMapData* m=all_maps[mapName].get();
// First pass: collect matching entries
vector<string> entries;
for(auto const&[id,zoneList]:m->zones){
for(const auto& z:zoneList){
if(!z.trackable)continue;
double dist=distance_to_zone_3d(px,py,pz,z.min_x,z.max_x,z.min_y,z.max_y,z.min_z,z.max_z);
if(dist<=distance){
entries.push_back(to_string((int)z.min_x)+":"+to_string((int)z.max_x)+":"+
to_string((int)z.min_y)+":"+to_string((int)z.max_y)+":"+
to_string((int)z.min_z)+":"+to_string((int)z.max_z)+":"+
z.text+":"+to_string(z.id));
}
}
}
// Second pass: fill array
CScriptArray* arr=CScriptArray::Create(arrayType,(asUINT)entries.size());
for(asUINT i=0;i<entries.size();i++){
((string*)(arr->At(i)))->assign(entries[i]);
}
return arr;
}
void map_add_safe_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz){
if(all_maps.find(mapName)==all_maps.end())return;
MapSafeZone sz;
sz.id=id;
sz.min_x=minx;sz.max_x=maxx;
sz.min_y=miny;sz.max_y=maxy;
sz.min_z=minz;sz.max_z=maxz;
all_maps[mapName]->safe_zones[id]=sz;
}
void map_remove_safe_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->safe_zones.erase(id);
}
}
bool map_is_safe(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
for(auto it=m->safe_zones.rbegin();it!=m->safe_zones.rend();++it){
const auto& sz=it->second;
if(x>=sz.min_x&&x<=sz.max_x&&
y>=sz.min_y&&y<=sz.max_y&&
z>=sz.min_z&&z<=sz.max_z){
return true;
}
}
return false;
}
void map_add_restricted_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,string items){
if(all_maps.find(mapName)==all_maps.end())return;
MapRestrictedZone rz;
rz.id=id;
rz.min_x=minx;rz.max_x=maxx;
rz.min_y=miny;rz.max_y=maxy;
rz.min_z=minz;rz.max_z=maxz;
stringstream ss(items);
string segment;
while(getline(ss,segment,'|')){
if(!segment.empty())rz.banned_items.push_back(segment);
}
all_maps[mapName]->restricted_zones[id]=rz;
}
void map_remove_restricted_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->restricted_zones.erase(id);
}
}
bool map_can_use_item(string mapName,float x,float y,float z,string item){
if(all_maps.find(mapName)==all_maps.end())return true;
GameMapData* m=all_maps[mapName].get();
for(auto it=m->restricted_zones.rbegin();it!=m->restricted_zones.rend();++it){
const auto& rz=it->second;
if(x>=rz.min_x&&x<=rz.max_x&&
y>=rz.min_y&&y<=rz.max_y&&
z>=rz.min_z&&z<=rz.max_z){
for(const string& banned:rz.banned_items){
if(banned==item)return false;
}
}
}
return true;
}
void map_add_thirst_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,int interval,int min_val,int max_val){
if(all_maps.find(mapName)==all_maps.end())return;
MapSurvivalZone z={id,minx,maxx,miny,maxy,minz,maxz,interval,min_val,max_val};
all_maps[mapName]->thirst_zones[id].push_back(z);
}
void map_remove_thirst_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->thirst_zones.erase(id);
}
}
string map_get_thirst_settings_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
for(auto it=m->thirst_zones.rbegin();it!=m->thirst_zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
return to_string(z_obj.interval)+":"+to_string(z_obj.min_val)+":"+to_string(z_obj.max_val);
}
}
}
return"";
}
void map_add_hunger_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,int interval,int min_val,int max_val){
if(all_maps.find(mapName)==all_maps.end())return;
MapSurvivalZone z={id,minx,maxx,miny,maxy,minz,maxz,interval,min_val,max_val};
all_maps[mapName]->hunger_zones[id].push_back(z);
}
void map_remove_hunger_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->hunger_zones.erase(id);
}
}
string map_get_hunger_settings_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
for(auto it=m->hunger_zones.rbegin();it!=m->hunger_zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
return to_string(z_obj.interval)+":"+to_string(z_obj.min_val)+":"+to_string(z_obj.max_val);
}
}
}
return"";
}
void map_add_health_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,int interval,int min_val,int max_val){
if(all_maps.find(mapName)==all_maps.end())return;
MapSurvivalZone z={id,minx,maxx,miny,maxy,minz,maxz,interval,min_val,max_val};
all_maps[mapName]->health_zones[id].push_back(z);
}
void map_remove_health_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->health_zones.erase(id);
}
}
string map_get_health_settings_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
for(auto it=m->health_zones.rbegin();it!=m->health_zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
return to_string(z_obj.interval)+":"+to_string(z_obj.min_val)+":"+to_string(z_obj.max_val);
}
}
}
return"";
}
void map_add_thirst_reset_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz){
if(all_maps.find(mapName)==all_maps.end())return;
MapReplenishZone z={id,minx,maxx,miny,maxy,minz,maxz};
all_maps[mapName]->thirst_reset_zones[id].push_back(z);
}
void map_remove_thirst_reset_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->thirst_reset_zones.erase(id);
}
}
bool map_is_thirst_reset_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
for(auto it=m->thirst_reset_zones.rbegin();it!=m->thirst_reset_zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
return true;
}
}
}
return false;
}
void map_add_hunger_reset_zone(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz){
if(all_maps.find(mapName)==all_maps.end())return;
MapReplenishZone z={id,minx,maxx,miny,maxy,minz,maxz};
all_maps[mapName]->hunger_reset_zones[id].push_back(z);
}
void map_remove_hunger_reset_zone(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->hunger_reset_zones.erase(id);
}
}
bool map_is_hunger_reset_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
for(auto it=m->hunger_reset_zones.rbegin();it!=m->hunger_reset_zones.rend();++it){
const auto& zoneList=it->second;
for(int i=zoneList.size()-1;i>=0;i--){
const auto& z_obj=zoneList[i];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
return true;
}
}
}
return false;
}
void map_add_climate(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,float min_t,float max_t,bool interior){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
MapClimate c;
c.id=id;
c.min_x=minx;c.max_x=maxx;
c.min_y=miny;c.max_y=maxy;
c.min_z=minz;c.max_z=maxz;
c.min_temp=min_t;
c.max_temp=max_t;
c.is_interior=interior;
m->climates[id].push_back(c);
register_climate_to_chunks(m,m->climates[id].back());
}
void map_remove_climate(string mapName,int id){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
if(m->climates.find(id)==m->climates.end())return;
vector<MapClimate>& targets=m->climates[id];
for(const auto& cl:targets){
unregister_climate_from_chunks(m,cl);
}
m->climates.erase(id);
}
string map_get_climate_at(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return"";
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->climate_chunks[i].find(chunkKey)!=m->climate_chunks[i].end()){
vector<int>& ids=m->climate_chunks[i][chunkKey];
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->climates.count(id)){
vector<MapClimate>& list=m->climates[id];
for(int j=list.size()-1;j>=0;j--){
const auto& c=list[j];
if(c.contains(x,y,z)){
return to_string(c.min_temp)+":"+to_string(c.max_temp)+":"+(c.is_interior?"1":"0");
}
}
}
}
}
}
return"";
}
bool map_is_interior(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return false;
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return false;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->climate_chunks[i].find(chunkKey)!=m->climate_chunks[i].end()){
vector<int>& ids=m->climate_chunks[i][chunkKey];
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->climates.count(id)){
vector<MapClimate>& list=m->climates[id];
for(int j=list.size()-1;j>=0;j--){
const auto& c=list[j];
if(c.contains(x,y,z)){
return c.is_interior;
}
}
}
}
}
}
return false;
}
void map_clear_climates(string mapName){
if(all_maps.find(mapName)==all_maps.end())return;
GameMapData* m=all_maps[mapName].get();
for(int i=0;i<TOTAL_FRAMES;i++)m->climate_chunks[i].clear();
m->climates.clear();
}
double climate_compute_time_factor(double current_time){
double hours_from_coldest=current_time-4.0;
if(hours_from_coldest<0)hours_from_coldest+=24.0;
return(1.0-cos(hours_from_coldest/24.0*2.0*3.14159265358979))/2.0;
}
ClimateInfo map_query_climate(string mapName,float x,float y,float z,double current_time){
ClimateInfo info;
info.found=false;
info.is_interior=false;
info.temp=0.0;
info.min_temp=0.0f;
info.max_temp=0.0f;
if(all_maps.find(mapName)==all_maps.end())return info;
GameMapData* m=all_maps[mapName].get();
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return info;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(x,y,z,size);
if(m->climate_chunks[i].find(chunkKey)!=m->climate_chunks[i].end()){
vector<int>& ids=m->climate_chunks[i][chunkKey];
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->climates.count(id)){
vector<MapClimate>& list=m->climates[id];
for(int j=list.size()-1;j>=0;j--){
const auto& c=list[j];
if(c.contains(x,y,z)){
info.found=true;
info.is_interior=c.is_interior;
info.min_temp=c.min_temp;
info.max_temp=c.max_temp;
if(c.is_interior){
info.temp=(c.min_temp+c.max_temp)*0.5;
}else{
double tf=climate_compute_time_factor(current_time);
info.temp=(double)c.min_temp+((double)c.max_temp-(double)c.min_temp)*tf;
}
return info;
}
}
}
}
}
}
return info;
}
void map_add_effect(string mapName,int id,float minx,float maxx,float miny,float maxy,float minz,float maxz,string type,string params){
if(all_maps.find(mapName)==all_maps.end())return;
if(id==-1){
int max_id=-1;
for(auto const&[k,v]:all_maps[mapName]->effects){
if(k>max_id)max_id=k;
}
id=max_id+1;
}
MapFX fx;
fx.id=id;
fx.min_x=minx;fx.max_x=maxx;
fx.min_y=miny;fx.max_y=maxy;
fx.min_z=minz;fx.max_z=maxz;
fx.fx_type=type;
fx.params=params;
all_maps[mapName]->effects[id]=fx;
}
void map_remove_effect(string mapName,int id){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->effects.erase(id);
}
}
string map_get_fx_from_location(string mapName,float x,float y,float z){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
for(auto const&[id,fx]:m->effects){
if(x>=fx.min_x&&x<=fx.max_x&&
y>=fx.min_y&&y<=fx.max_y&&
z>=fx.min_z&&z<=fx.max_z){
return fx.fx_type+":"+fx.params;
}
}
return"";
}
CScriptArray* map_get_fx_list_from_location(string mapName, float x, float y, float z){
asIScriptContext* ctx=asGetActiveContext();
asIScriptEngine* engine=ctx->GetEngine();
asITypeInfo* arrayType=engine->GetTypeInfoByDecl("array<string>");
if(all_maps.find(mapName)==all_maps.end())return CScriptArray::Create(arrayType,(asUINT)0);
GameMapData* m=all_maps[mapName].get();
vector<string> entries;
for(auto const&[id,fx]:m->effects){
if(x>=fx.min_x&&x<=fx.max_x&&
y>=fx.min_y&&y<=fx.max_y&&
z>=fx.min_z&&z<=fx.max_z){
entries.push_back(fx.fx_type+":"+fx.params);
}
}
CScriptArray* arr=CScriptArray::Create(arrayType,(asUINT)entries.size());
for(asUINT i=0;i<entries.size();i++){
((string*)(arr->At(i)))->assign(entries[i]);
}
return arr;
}
/* top_wins=true resolves each cell with top_object_at (highest id wins) instead
of the legacy smallest-frame-first scan, which depends on insertion order, and treats an empty cell as a wall. */
static const string PATH_AIR_TYPE="air";
string map_find_path(string mapName,int sx,int sy,int sz,int ex,int ey,int ez,string ruleString,int limit,bool partial_match,bool top_wins){
if(all_maps.find(mapName)==all_maps.end())return"";
GameMapData* m=all_maps[mapName].get();
map<string,int>costs=parse_rules(ruleString);
if(sx<MIN_COORD_LIMIT||sx>MAX_COORD_LIMIT||ex<MIN_COORD_LIMIT||ex>MAX_COORD_LIMIT)return"";
bool ghostMode=(costs.count("ignore_walls")&&costs["ignore_walls"]==1);
auto defaultIt=costs.find("default");
const bool hasDefaultCost=defaultIt!=costs.end();
const int defaultCost=hasDefaultCost?defaultIt->second:1;
unordered_map<unsigned long long,Node*>allNodes;
vector<unique_ptr<Node>>nodeGuard;
priority_queue<Node*,vector<Node*>,CompareNode>openSet;
auto createNode=[&](int x,int y,int z,float g,float h,Node* p)->Node*{
auto n=make_unique<Node>();
n->x=x;n->y=y;n->z=z;
n->g_cost=g;n->h_cost=h;
n->parent=p;
Node* ptr=n.get();
nodeGuard.push_back(move(n));
return ptr;
};
Node* startNode=createNode(sx,sy,sz,0,0,nullptr);
openSet.push(startNode);
allNodes[get_coord_hash(sx,sy,sz)]=startNode;
string resultPath="";
int max_iterations=(limit>0)?limit:15000;
int iter=0;
int dirs[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
while(!openSet.empty()&&iter<max_iterations){
iter++;
Node* current=openSet.top();
openSet.pop();
if(current->x==ex&&current->y==ey&&current->z==ez){
Node* temp=current;
while(temp!=nullptr){
if(temp->parent!=nullptr){
resultPath=to_string(temp->x)+","+to_string(temp->y)+","+to_string(temp->z)+";"+resultPath;
}
temp=temp->parent;
}
if(!resultPath.empty()&&resultPath.back()==';')resultPath.pop_back();
break;
}
for(int i=0;i<6;i++){
int nx=current->x+dirs[i][0];
int ny=current->y+dirs[i][1];
int nz=current->z+dirs[i][2];
if(nx<MIN_COORD_LIMIT||nx>MAX_COORD_LIMIT||ny<MIN_COORD_LIMIT||ny>MAX_COORD_LIMIT)continue;
if(nx<m->world_min_x||nx>m->world_max_x||ny<m->world_min_y||ny>m->world_max_y||nz<m->world_min_z||nz>m->world_max_z)continue;
unsigned long long nKey=get_coord_hash(nx,ny,nz);
if(allNodes.count(nKey)){
if(current->g_cost+1>=allNodes[nKey]->g_cost)continue;
}
const string* tileType=&PATH_AIR_TYPE;
bool isSolidWall=false;
if(top_wins){
const MapObject* top=top_object_at(m,nx,ny,nz);
// An empty cell is not walkable here, otherwise "default" costs tunnel through the void.
if(top){tileType=&top->type;isSolidWall=top->is_wall;}
else isSolidWall=true;
}else for(int f=TOTAL_FRAMES-1;f>=0;f--){
int size=FRAME_SIZES[f];
unsigned long long chunkKey=get_chunk_hash(nx,ny,nz,size);
if(m->chunks[f].find(chunkKey)!=m->chunks[f].end()){
vector<int>& ids=m->chunks[f][chunkKey];
for(int ii=ids.size()-1;ii>=0;ii--){
int id=ids[ii];
if(m->objects.count(id)){
vector<MapObject>& list=m->objects[id];
for(int j=list.size()-1;j>=0;j--){
const auto& obj=list[j];
if(obj.contains(nx,ny,nz)){
tileType=&obj.type;
if(obj.is_wall)isSolidWall=true;
goto found_tile;
}
}
}
}
}
}
found_tile:;
int moveCost=1;
if(isSolidWall){
moveCost=ghostMode?1:WALL_COST;
}else{
bool costFound=false;
if(!partial_match){
auto ct=costs.find(*tileType);
if(ct!=costs.end()){
moveCost=ct->second;
costFound=true;
}
}else{
for(auto const&[rule,cost]:costs){
if(tileType->compare(0,rule.size(),rule)==0){
moveCost=cost;
costFound=true;
break;
}
}
}
if(!costFound&&hasDefaultCost){
moveCost=defaultCost;
}
}
if(moveCost>=WALL_COST)continue;
float newGCost=current->g_cost+moveCost;
if(allNodes.count(nKey)){
Node* neighbor=allNodes[nKey];
if(newGCost<neighbor->g_cost){
neighbor->g_cost=newGCost;
neighbor->parent=current;
openSet.push(neighbor);
}
}else{
float h=abs(nx-ex)+abs(ny-ey)+abs(nz-ez);
Node* neighbor=createNode(nx,ny,nz,newGCost,h,current);
allNodes[nKey]=neighbor;
openSet.push(neighbor);
}
}
}
return resultPath;
}
void map_set_min_x(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_min_x=val;
}
}
void map_set_max_x(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_max_x=val;
}
}
void map_set_min_y(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_min_y=val;
}
}
void map_set_max_y(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_max_y=val;
}
}
void map_set_min_z(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_min_z=val;
}
}
void map_set_max_z(string mapName,float val){
if(all_maps.find(mapName)!=all_maps.end()){
all_maps[mapName]->world_max_z=val;
}
}
float map_get_min_x(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_min_x;
}
return 0.0f;
}
float map_get_max_x(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_max_x;
}
return 0.0f;
}
float map_get_min_y(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_min_y;
}
return 0.0f;
}
float map_get_max_y(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_max_y;
}
return 0.0f;
}
float map_get_min_z(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_min_z;
}
return 0.0f;
}
float map_get_max_z(string mapName){
if(all_maps.find(mapName)!=all_maps.end()){
return all_maps[mapName]->world_max_z;
}
return 0.0f;
}
MapVector3 map_get_escape_coords(string mapName,float px,float py,float pz,int max_radius){
MapVector3 result={px,py,pz};
if(all_maps.find(mapName)==all_maps.end())return result;
GameMapData* m=all_maps[mapName].get();
if(px<m->world_min_x)px=m->world_min_x;
if(px>m->world_max_x)px=m->world_max_x;
if(py<m->world_min_y)py=m->world_min_y;
if(py>m->world_max_y)py=m->world_max_y;
if(pz<m->world_min_z)pz=m->world_min_z;
if(pz>m->world_max_z)pz=m->world_max_z;
result.x=px;result.y=py;result.z=pz;
/* Bir noktanin duvar icinde olup olmadigini kontrol et */
auto is_inside_wall=[&](float cx,float cy,float cz)->bool{
for(int i=TOTAL_FRAMES-1;i>=0;i--){
int size=FRAME_SIZES[i];
unsigned long long chunkKey=get_chunk_hash(cx,cy,cz,size);
if(m->chunks[i].find(chunkKey)!=m->chunks[i].end()){
vector<int>& ids=m->chunks[i][chunkKey];
for(int k=ids.size()-1;k>=0;k--){
int id=ids[k];
if(m->objects.count(id)){
vector<MapObject>& list=m->objects[id];
for(int j=list.size()-1;j>=0;j--){
const auto& obj=list[j];
if(obj.contains(cx,cy,cz)){
return obj.is_wall;
}
}
}
}
}
}
return false;
};
/* Oyuncu zaten guvenli bir platform ustundeyse dokunma */
auto is_on_platform=[&](float cx,float cy,float cz)->bool{
for(auto& pair:m->objects){
for(auto& obj:pair.second){
if(!obj.is_wall&&obj.contains(cx,cy,cz))return true;
}
}
return false;
};
if(is_on_platform(px,py,pz)&&!is_inside_wall(px,py,pz))return result;
/* Tum platformlari tarayip oyuncuya en yakin guvenlisini bul */
if(max_radius<=0)max_radius=20;
float max_dist_sq=(float)max_radius*(float)max_radius;
float best_dist_sq=max_dist_sq;
bool found=false;
for(auto& pair:m->objects){
for(auto& obj:pair.second){
if(obj.is_wall)continue;
/* Objenin AABB sinirlarina en yakin noktayi hesapla (clamp) */
float cx=px,cy=py,cz=pz;
if(cx<obj.min_x)cx=obj.min_x;
else if(cx>obj.max_x)cx=obj.max_x;
if(cy<obj.min_y)cy=obj.min_y;
else if(cy>obj.max_y)cy=obj.max_y;
if(cz<obj.min_z)cz=obj.min_z;
else if(cz>obj.max_z)cz=obj.max_z;
float dx=cx-px,dy=cy-py,dz=cz-pz;
float dist_sq=dx*dx+dy*dy+dz*dz;
if(dist_sq>=best_dist_sq)continue;
if(dist_sq>max_dist_sq)continue;
/* Bu nokta bir duvar icinde mi kontrol et */
if(is_inside_wall(cx,cy,cz))continue;
best_dist_sq=dist_sq;
result.x=cx;result.y=cy;result.z=cz;
found=true;
}
}
return result;
}
/* ============================================================
   CELL INDEX AND LAYER WORLDS: queries
   ============================================================ */
static GameMapData* ix_map(const string& name){
auto it=all_maps.find(name);
return(it==all_maps.end())?nullptr:it->second.get();
}
/* Whether the legacy chunks list id at the point in any frame: what lets
   top_object_at and map_is_stair see an irregular object there. */
static bool ix_listed(GameMapData* m,int id,float x,float y,float z){
for(int i=0;i<TOTAL_FRAMES;i++){
auto ck=m->chunks[i].find(get_chunk_hash(x,y,z,FRAME_SIZES[i]));
if(ck==m->chunks[i].end())continue;
for(int v:ck->second){
if(v==id)return true;
}
}
return false;
}
/* top_object_at, through the index when the map has one. */
static const MapObject* ix_top(GameMapData* m,float x,float y,float z){
const CellIndex* ix=m->index.get();
if(ix==nullptr)return top_object_at(m,x,y,z);
if(!(x>=MIN_COORD_LIMIT&&x<=MAX_COORD_LIMIT)||y!=y||z!=z)return nullptr;
int fx=ix_floor(x),fy=ix_floor(y),fz=ix_floor(z);
const vector<IxSlot>& slots=ix->slots;
/* Above every key of id INT_MIN, which top_object_at never answers. */
long long best=(long long)INT_MIN*4294967296LL+4294967295LL;
const IxSlot* hit=nullptr;
const IxNode* nodes=ix->all.nodes.data();
for(int l=0;l<IX_LEVELS;l++){
for(unsigned n=ix_head(ix->all.grids[l],ix_key(fx>>IX_SHIFT_XY[l],fy>>IX_SHIFT_XY[l],fz>>IX_SHIFT_Z[l]));n!=IX_NIL;n=nodes[n].next){
const IxSlot& s=slots[nodes[n].slot];
if(s.key<=best)break;
if(s.contains(x,y,z)){best=s.key;hit=&s;break;}
}
}
const vector<unsigned>& big=ix->all.big;
for(size_t i=big.size();i>0;i--){
const IxSlot& s=slots[big[i-1]];
if(s.key<=best)break;
if(s.contains(x,y,z)){best=s.key;hit=&s;break;}
}
for(unsigned si:ix->irregular){
const IxSlot& s=slots[si];
if(s.key>best&&s.contains(x,y,z)&&ix_listed(m,s.id,x,y,z)){best=s.key;hit=&s;}
}
return hit?&(*hit->list)[hit->pos]:nullptr;
}
/* map_is_stair on a map pointer: any listed stair object holding the point. */
static bool legacy_stair(GameMapData* m,float x,float y,float z){
if(x<MIN_COORD_LIMIT||x>MAX_COORD_LIMIT)return false;
for(int i=TOTAL_FRAMES-1;i>=0;i--){
auto ck=m->chunks[i].find(get_chunk_hash(x,y,z,FRAME_SIZES[i]));
if(ck==m->chunks[i].end())continue;
for(int id:ck->second){
auto ob=m->objects.find(id);
if(ob==m->objects.end())continue;
for(const auto& obj:ob->second){
if(obj.contains(x,y,z)&&obj.stair)return true;
}
}
}
return false;
}
static bool ix_stair(GameMapData* m,float x,float y,float z){
const CellIndex* ix=m->index.get();
if(ix==nullptr)return legacy_stair(m,x,y,z);
if(!(x>=MIN_COORD_LIMIT&&x<=MAX_COORD_LIMIT)||y!=y||z!=z)return false;
int fx=ix_floor(x),fy=ix_floor(y),fz=ix_floor(z);
const vector<IxSlot>& slots=ix->slots;
const IxNode* nodes=ix->stairs.nodes.data();
for(int l=0;l<IX_LEVELS;l++){
for(unsigned n=ix_head(ix->stairs.grids[l],ix_key(fx>>IX_SHIFT_XY[l],fy>>IX_SHIFT_XY[l],fz>>IX_SHIFT_Z[l]));n!=IX_NIL;n=nodes[n].next){
if(slots[nodes[n].slot].contains(x,y,z))return true;
}
}
for(unsigned si:ix->stairs.big){
if(slots[si].contains(x,y,z))return true;
}
for(unsigned si:ix->irregular){
const IxSlot& s=slots[si];
if(s.stair&&s.contains(x,y,z)&&ix_listed(m,s.id,x,y,z))return true;
}
return false;
}
/* Makes the map's cell index from what it holds and keeps it from then on;
   true when the map exists (an index already there stays). */
bool map_index_enable(const string& mapName){
GameMapData* m=ix_map(mapName);
if(m==nullptr)return false;
if(m->index)return true;
m->index=make_unique<CellIndex>();
for(auto& entry:m->objects){
const vector<MapObject>& list=entry.second;
for(unsigned pos=0;pos<list.size();pos++)ix_add_at(m,entry.first,list,pos);
}
return true;
}
bool map_index_enabled(const string& mapName){
GameMapData* m=ix_map(mapName);
return m!=nullptr&&m->index!=nullptr;
}
/* Bucket entries plus big slots of the index, 0 without one: its size, for
   benchmarks and budgets. */
int map_index_entries(const string& mapName){
GameMapData* m=ix_map(mapName);
if(m==nullptr||!m->index)return 0;
const CellIndex* ix=m->index.get();
long long n=ix->all.entries+ix->stairs.entries+(long long)ix->all.big.size()+(long long)ix->stairs.big.size()+(long long)ix->irregular.size();
return n>INT_MAX?INT_MAX:(int)n;
}
/* map_get_top_tile_at and map_is_top_wall_at in one call, through the index
   when the map has one: the top type, "" and false for none. */
string map_index_top_at(const string& mapName,float x,float y,float z,bool& wall){
wall=false;
GameMapData* m=ix_map(mapName);
if(m==nullptr)return "";
const MapObject* t=ix_top(m,x,y,z);
if(t==nullptr)return "";
wall=t->is_wall;
return t->type;
}
/* map_is_stair, through the index when the map has one. */
bool map_index_is_stair(const string& mapName,float x,float y,float z){
GameMapData* m=ix_map(mapName);
return m!=nullptr&&ix_stair(m,x,y,z);
}
static bool layer_before(const WorldLayer& a,const WorldLayer& b){
if(a.rank!=b.rank)return a.rank<b.rank;
if(a.sub!=b.sub)return a.sub<b.sub;
return a.m->name<b.m->name;
}
/* Puts the map into world at rank (ties by sub, then by map name; a higher
   one wins), with the box its objects lie in; a map is in one world at most, so
   joining again moves or re-ranks it. False when the map does not exist. */
bool map_layer_join(const string& mapName,const string& world,int rank,int sub,float minx,float maxx,float miny,float maxy,float minz,float maxz){
GameMapData* m=ix_map(mapName);
if(m==nullptr)return false;
world_leave(m);
WorldLayer L={m,rank,sub,minx,maxx,miny,maxy,minz,maxz};
vector<WorldLayer>& v=g_worlds[world].layers;
size_t i=v.size();
while(i>0&&layer_before(L,v[i-1]))i--;
v.insert(v.begin()+i,L);
m->in_world=true;
m->layer_world=world;
return true;
}
void map_layer_leave(const string& mapName){
GameMapData* m=ix_map(mapName);
if(m!=nullptr)world_leave(m);
}
void map_world_pass(const string& world,const string& pass_type,const string& fallback_prefix){
LayerWorld& w=g_worlds[world];
w.pass_type=pass_type;
w.fallback_prefix=fallback_prefix;
}
/* Takes every map out of world (the maps stay) and forgets its pass marks. */
void map_world_clear(const string& world){
auto it=g_worlds.find(world);
if(it==g_worlds.end())return;
for(WorldLayer& L:it->second.layers){
L.m->in_world=false;
L.m->layer_world.clear();
}
g_worlds.erase(it);
}
int map_world_layer_count(const string& world){
auto it=g_worlds.find(world);
return(it==g_worlds.end())?0:(int)it->second.layers.size();
}
static inline bool layer_holds(const WorldLayer& L,float x,float y,float z){
return x>=L.min_x&&x<=L.max_x&&y>=L.min_y&&y<=L.max_y&&z>=L.min_z&&z<=L.max_z;
}
/* The object answering the point by the rank rule, null for none; sill is the
   first fallback-prefixed object passed on the way down, null for none. */
static const MapObject* world_top(const LayerWorld& w,float x,float y,float z,const MapObject*& sill){
sill=nullptr;
const string& pass=w.pass_type;
const string& pre=w.fallback_prefix;
for(size_t i=w.layers.size();i>0;i--){
const WorldLayer& L=w.layers[i-1];
if(!layer_holds(L,x,y,z))continue;
const MapObject* t=ix_top(L.m,x,y,z);
if(t==nullptr)continue;
if(!pass.empty()&&t->type==pass)continue;
if(!pre.empty()&&t->type.size()>pre.size()&&t->type.compare(0,pre.size(),pre)==0){
if(sill==nullptr)sill=t;
continue;
}
return t;
}
return nullptr;
}
/* The world's type at the point and whether it is a wall: "" and false for
   none, a fallback's rest (never a wall) when only one answered. */
string map_world_top_at(const string& world,float x,float y,float z,bool& wall){
wall=false;
auto it=g_worlds.find(world);
if(it==g_worlds.end())return "";
const MapObject* sill;
const MapObject* t=world_top(it->second,x,y,z,sill);
if(t!=nullptr){
wall=t->is_wall;
return t->type;
}
if(sill!=nullptr)return sill->type.substr(it->second.fallback_prefix.size());
return "";
}
/* map_world_top_at without the type: 0 nothing, 1 a floor (no wall, a fallback
   included), 2 a wall. No string leaves the plugin. */
int map_world_cell_at(const string& world,float x,float y,float z){
auto it=g_worlds.find(world);
if(it==g_worlds.end())return 0;
const MapObject* sill;
const MapObject* t=world_top(it->second,x,y,z,sill);
if(t!=nullptr)return t->is_wall?2:1;
return sill!=nullptr?1:0;
}
/* Whether any map of the world whose box holds the point has a stair there
   (map_is_stair per map, whatever wins the cell). */
bool map_world_stair_at(const string& world,float x,float y,float z){
auto it=g_worlds.find(world);
if(it==g_worlds.end())return false;
const vector<WorldLayer>& v=it->second.layers;
for(size_t i=v.size();i>0;i--){
const WorldLayer& L=v[i-1];
if(layer_holds(L,x,y,z)&&ix_stair(L.m,x,y,z))return true;
}
return false;
}
/* map_get_zone_at of the highest-ranked map whose box holds the point and
   that answers with a text. */
string map_world_zone_at(const string& world,float x,float y,float z){
auto it=g_worlds.find(world);
if(it==g_worlds.end())return "";
const vector<WorldLayer>& v=it->second.layers;
for(size_t i=v.size();i>0;i--){
const WorldLayer& L=v[i-1];
if(!layer_holds(L,x,y,z))continue;
GameMapData* m=L.m;
const string* text=nullptr;
for(auto zt=m->zones.rbegin();zt!=m->zones.rend()&&text==nullptr;++zt){
const auto& zoneList=zt->second;
for(int k=(int)zoneList.size()-1;k>=0;k--){
const auto& z_obj=zoneList[k];
if(x>=z_obj.min_x&&x<=z_obj.max_x&&y>=z_obj.min_y&&y<=z_obj.max_y&&z>=z_obj.min_z&&z<=z_obj.max_z){
text=&z_obj.text;
break;
}
}
}
if(text!=nullptr&&!text->empty())return *text;
}
return "";
}
/* array<string>, looked up once (plugin_main, or the first call should the
   engine not know it yet then): map_world_fx_at is on a game's audio path. */
static asITypeInfo* g_string_array_type=nullptr;
static asITypeInfo* string_array_type(){
if(g_string_array_type==nullptr)g_string_array_type=asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>");
return g_string_array_type;
}
/* map_get_fx_list_from_location of every map whose box holds the point, the
   lowest-ranked first, as one list. */
CScriptArray* map_world_fx_at(const string& world,float x,float y,float z){
asITypeInfo* arrayType=string_array_type();
vector<const MapFX*> found;
auto it=g_worlds.find(world);
if(it!=g_worlds.end()){
for(const WorldLayer& L:it->second.layers){
if(!layer_holds(L,x,y,z))continue;
for(auto const&[id,fx]:L.m->effects){
if(x>=fx.min_x&&x<=fx.max_x&&y>=fx.min_y&&y<=fx.max_y&&z>=fx.min_z&&z<=fx.max_z)found.push_back(&fx);
}
}
}
CScriptArray* arr=CScriptArray::Create(arrayType,(asUINT)found.size());
for(asUINT i=0;i<found.size();i++){
((string*)(arr->At(i)))->assign(found[i]->fx_type+":"+found[i]->params);
}
return arr;
}
/* The world's maps in rank order, the lowest first. */
CScriptArray* map_world_layers(const string& world){
asITypeInfo* arrayType=string_array_type();
auto it=g_worlds.find(world);
asUINT n=(it==g_worlds.end())?0:(asUINT)it->second.layers.size();
CScriptArray* arr=CScriptArray::Create(arrayType,n);
for(asUINT i=0;i<n;i++){
((string*)(arr->At(i)))->assign(it->second.layers[i].m->name);
}
return arr;
}

// Generic wrappers: AngelScript native calling convention on Linux cannot
// return value types (vector3/climate_info) by value, so these registrations
// must go through asCALL_GENERIC on every platform.
static void map_get_min_value_generic(asIScriptGeneric* gen){MapVector3 v=map_get_min_value(*(string*)gen->GetArgObject(0));gen->SetReturnObject(&v);}
static void map_get_max_value_generic(asIScriptGeneric* gen){MapVector3 v=map_get_max_value(*(string*)gen->GetArgObject(0));gen->SetReturnObject(&v);}
static void map_get_escape_coords_generic(asIScriptGeneric* gen){MapVector3 v=map_get_escape_coords(*(string*)gen->GetArgObject(0),gen->GetArgFloat(1),gen->GetArgFloat(2),gen->GetArgFloat(3),gen->GetArgDWord(4));gen->SetReturnObject(&v);}
static void map_query_climate_generic(asIScriptGeneric* gen){ClimateInfo v=map_query_climate(*(string*)gen->GetArgObject(0),gen->GetArgFloat(1),gen->GetArgFloat(2),gen->GetArgFloat(3),gen->GetArgDouble(4));gen->SetReturnObject(&v);}
plugin_main(nvgt_plugin_shared* shared){
prepare_plugin(shared);
CScriptArray::SetMemoryFunctions(std::malloc, std::free);
shared->script_engine->RegisterObjectType("vector3",sizeof(MapVector3),asOBJ_VALUE|asOBJ_POD|asOBJ_APP_CLASS_CA);
shared->script_engine->RegisterObjectProperty("vector3","float x",asOFFSET(MapVector3,x));
shared->script_engine->RegisterObjectProperty("vector3","float y",asOFFSET(MapVector3,y));
shared->script_engine->RegisterObjectProperty("vector3","float z",asOFFSET(MapVector3,z));
shared->script_engine->RegisterObjectBehaviour("vector3",asBEHAVE_CONSTRUCT,"void f()",asFUNCTION(ConstructVector3),asCALL_CDECL_OBJLAST);
shared->script_engine->RegisterObjectBehaviour("vector3",asBEHAVE_CONSTRUCT,"void f(float, float, float)",asFUNCTION(ConstructVector3Init),asCALL_CDECL_OBJLAST);
shared->script_engine->RegisterObjectType("climate_info",sizeof(ClimateInfo),asOBJ_VALUE|asOBJ_POD|asOBJ_APP_CLASS_CA);
shared->script_engine->RegisterObjectProperty("climate_info","bool found",asOFFSET(ClimateInfo,found));
shared->script_engine->RegisterObjectProperty("climate_info","bool is_interior",asOFFSET(ClimateInfo,is_interior));
shared->script_engine->RegisterObjectProperty("climate_info","double temp",asOFFSET(ClimateInfo,temp));
shared->script_engine->RegisterObjectProperty("climate_info","float min_temp",asOFFSET(ClimateInfo,min_temp));
shared->script_engine->RegisterObjectProperty("climate_info","float max_temp",asOFFSET(ClimateInfo,max_temp));
shared->script_engine->RegisterObjectBehaviour("climate_info",asBEHAVE_CONSTRUCT,"void f()",asFUNCTION(ConstructClimateInfo),asCALL_CDECL_OBJLAST);
shared->script_engine->RegisterGlobalFunction("void map_create(string name)",asFUNCTION(map_create),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_delete(string name)",asFUNCTION(map_delete),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_reset_system()",asFUNCTION(map_reset_system),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_center(string map, float x, float y, float z)",asFUNCTION(map_set_center),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_center_x(string map)",asFUNCTION(map_get_center_x),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_center_y(string map)",asFUNCTION(map_get_center_y),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_center_z(string map)",asFUNCTION(map_get_center_z),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_owner(string map, string owner)",asFUNCTION(map_set_owner),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_owner(string map)",asFUNCTION(map_get_owner),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_description(string map, string desc)",asFUNCTION(map_set_description),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_description(string map)",asFUNCTION(map_get_description),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_storage(string map, string data)",asFUNCTION(map_set_storage),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_storage(string map)",asFUNCTION(map_get_storage),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_hours(string map, int open, int close)",asFUNCTION(map_set_hours),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_get_open_hour(string map)",asFUNCTION(map_get_open_hour),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_get_close_hour(string map)",asFUNCTION(map_get_close_hour),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_all_map_names(string delimiter=\"|\")",asFUNCTION(map_get_all_map_names),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("vector3 map_get_min_value(string map)",asFUNCTION(map_get_min_value_generic),asCALL_GENERIC);
shared->script_engine->RegisterGlobalFunction("vector3 map_get_max_value(string map)",asFUNCTION(map_get_max_value_generic),asCALL_GENERIC);
shared->script_engine->RegisterGlobalFunction("void map_add_tile(string map, float minx, float maxx, float miny, float maxy, float minz, float maxz, string type, int id, bool trackable=false, bool stair=true)",asFUNCTION(map_add_tile),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_wall(string map, float minx, float maxx, float miny, float maxy, float minz, float maxz, string type, int id)",asFUNCTION(map_add_wall),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_tile_from_id(string map, int id)",asFUNCTION(map_remove_tile_from_id),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_tile_at(string map, float x, float y, float z)",asFUNCTION(map_get_tile_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_top_tile_at(string map, float x, float y, float z)",asFUNCTION(map_get_top_tile_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_occ_clear_areas()",asFUNCTION(map_occ_clear_areas),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_occ_add_area(string world, string plugin_map, float minx, float maxx, float miny, float maxy, float minz, float maxz, float ox, float oy, float oz, int priority, bool split, bool passthrough)",asFUNCTION(map_occ_add_area),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_occ_clear_weights()",asFUNCTION(map_occ_clear_weights),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_occ_weight(string type, double oct_per_unit)",asFUNCTION(map_occ_weight),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_occ_boundary(string type, double oct)",asFUNCTION(map_occ_boundary),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_occ_area_count()",asFUNCTION(map_occ_area_count),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("double map_occlusion_amount(string world, double x1, double y1, double z1, double x2, double y2, double z2)",asFUNCTION(map_occlusion_amount),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_tile_index_from_id(string map, int id)",asFUNCTION(map_get_tile_index_from_id),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_tile_list(string map, float px, float py, float pz, int dist, string parse=\":\")",asFUNCTION(map_get_tile_list),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_stair(string map, float x, float y, float z)",asFUNCTION(map_is_stair),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_wall_at(string map, float x, float y, float z, bool respect_override = false)",asFUNCTION(map_is_wall_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_top_wall_at(string map, float x, float y, float z)",asFUNCTION(map_is_top_wall_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_set_wall_by_id(string map, int id, bool wall)",asFUNCTION(map_set_wall_by_id),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_zone(string map, float minx, float maxx, float miny, float maxy, float minz, float maxz, int id, string text, bool trackable=false)",asFUNCTION(map_add_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_zone(string map, int id)",asFUNCTION(map_remove_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_zone_at(string map, float x, float y, float z)",asFUNCTION(map_get_zone_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_zone_list(string map)",asFUNCTION(map_get_zone_list),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string[]@ map_get_zone_list_nearby(string map, double px, double py, double pz, double distance)",asFUNCTION(map_get_zone_list_nearby),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_safe_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz)",asFUNCTION(map_add_safe_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_safe_zone(string map, int id)",asFUNCTION(map_remove_safe_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_safe(string map, float x, float y, float z)",asFUNCTION(map_is_safe),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_restricted_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, string items)",asFUNCTION(map_add_restricted_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_restricted_zone(string map, int id)",asFUNCTION(map_remove_restricted_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_can_use_item(string map, float x, float y, float z, string item)",asFUNCTION(map_can_use_item),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_climate(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, float min_t, float max_t, bool interior)",asFUNCTION(map_add_climate),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_climate(string map, int id)",asFUNCTION(map_remove_climate),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_climate_at(string map, float x, float y, float z)",asFUNCTION(map_get_climate_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_interior(string map, float x, float y, float z)",asFUNCTION(map_is_interior),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("climate_info map_query_climate(string map, float x, float y, float z, double current_time)",asFUNCTION(map_query_climate_generic),asCALL_GENERIC);
shared->script_engine->RegisterGlobalFunction("void map_clear_climates(string map)",asFUNCTION(map_clear_climates),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_find_path(string map, int sx, int sy, int sz, int ex, int ey, int ez, string rules, int limit=15000, bool partial=false, bool top_wins=false)",asFUNCTION(map_find_path),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_effect(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, string type, string params)",asFUNCTION(map_add_effect),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_effect(string map, int id)",asFUNCTION(map_remove_effect),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_fx_from_location(string map, float x, float y, float z)",asFUNCTION(map_get_fx_from_location),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string[]@ map_get_fx_list_from_location(string map, float x, float y, float z)",asFUNCTION(map_get_fx_list_from_location),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_thirst_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, int interval, int min_val, int max_val)",asFUNCTION(map_add_thirst_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_thirst_zone(string map, int id)",asFUNCTION(map_remove_thirst_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_thirst_settings_at(string map, float x, float y, float z)",asFUNCTION(map_get_thirst_settings_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_hunger_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, int interval, int min_val, int max_val)",asFUNCTION(map_add_hunger_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_hunger_zone(string map, int id)",asFUNCTION(map_remove_hunger_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_hunger_settings_at(string map, float x, float y, float z)",asFUNCTION(map_get_hunger_settings_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_health_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz, int interval, int min_val, int max_val)",asFUNCTION(map_add_health_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_health_zone(string map, int id)",asFUNCTION(map_remove_health_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_get_health_settings_at(string map, float x, float y, float z)",asFUNCTION(map_get_health_settings_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_thirst_reset_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz)",asFUNCTION(map_add_thirst_reset_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_thirst_reset_zone(string map, int id)",asFUNCTION(map_remove_thirst_reset_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_thirst_reset_at(string map, float x, float y, float z)",asFUNCTION(map_is_thirst_reset_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_add_hunger_reset_zone(string map, int id, float minx, float maxx, float miny, float maxy, float minz, float maxz)",asFUNCTION(map_add_hunger_reset_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_remove_hunger_reset_zone(string map, int id)",asFUNCTION(map_remove_hunger_reset_zone),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_is_hunger_reset_at(string map, float x, float y, float z)",asFUNCTION(map_is_hunger_reset_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_min_x(string map, float val)",asFUNCTION(map_set_min_x),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_max_x(string map, float val)",asFUNCTION(map_set_max_x),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_min_y(string map, float val)",asFUNCTION(map_set_min_y),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_max_y(string map, float val)",asFUNCTION(map_set_max_y),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_min_z(string map, float val)",asFUNCTION(map_set_min_z),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_set_max_z(string map, float val)",asFUNCTION(map_set_max_z),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_min_x(string map)",asFUNCTION(map_get_min_x),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_max_x(string map)",asFUNCTION(map_get_max_x),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_min_y(string map)",asFUNCTION(map_get_min_y),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_max_y(string map)",asFUNCTION(map_get_max_y),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_min_z(string map)",asFUNCTION(map_get_min_z),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("float map_get_max_z(string map)",asFUNCTION(map_get_max_z),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("vector3 map_get_escape_coords(string map, float px, float py, float pz, int max_radius=20)",asFUNCTION(map_get_escape_coords_generic),asCALL_GENERIC);
shared->script_engine->RegisterGlobalFunction("bool map_exists(string map)",asFUNCTION(map_exists),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_index_enable(const string &in map)",asFUNCTION(map_index_enable),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_index_enabled(const string &in map)",asFUNCTION(map_index_enabled),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_index_entries(const string &in map)",asFUNCTION(map_index_entries),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_index_top_at(const string &in map, float x, float y, float z, bool &out wall)",asFUNCTION(map_index_top_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_index_is_stair(const string &in map, float x, float y, float z)",asFUNCTION(map_index_is_stair),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_layer_join(const string &in map, const string &in world, int rank, int sub, float minx, float maxx, float miny, float maxy, float minz, float maxz)",asFUNCTION(map_layer_join),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_layer_leave(const string &in map)",asFUNCTION(map_layer_leave),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_world_pass(const string &in world, const string &in pass_type, const string &in fallback_prefix)",asFUNCTION(map_world_pass),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("void map_world_clear(const string &in world)",asFUNCTION(map_world_clear),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_world_layer_count(const string &in world)",asFUNCTION(map_world_layer_count),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string[]@ map_world_layers(const string &in world)",asFUNCTION(map_world_layers),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_world_top_at(const string &in world, float x, float y, float z, bool &out wall)",asFUNCTION(map_world_top_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("int map_world_cell_at(const string &in world, float x, float y, float z)",asFUNCTION(map_world_cell_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("bool map_world_stair_at(const string &in world, float x, float y, float z)",asFUNCTION(map_world_stair_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string map_world_zone_at(const string &in world, float x, float y, float z)",asFUNCTION(map_world_zone_at),asCALL_CDECL);
shared->script_engine->RegisterGlobalFunction("string[]@ map_world_fx_at(const string &in world, float x, float y, float z)",asFUNCTION(map_world_fx_at),asCALL_CDECL);
g_string_array_type=shared->script_engine->GetTypeInfoByDecl("array<string>");
return true;
}