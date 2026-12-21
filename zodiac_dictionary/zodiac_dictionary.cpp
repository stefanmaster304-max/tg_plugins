// zodiac_dictionary.cpp: the Zodiac kit's script dictionary (D:\bgdk src/core/types/dictionary.hpp/.cpp) as an NVGT plugin, loaded with
// `#pragma plugin zodiac_dictionary`. It registers `zodiac_dictionary_value` and `zodiac_dictionary`, a hash table from string keys to values of
// any script type that keeps its keys in insertion order. NVGT's own `dictionary` and `dictionaryValue` stay untouched.
// Contract (Zodiac's, with the type names of this port):
// - Script API (snake_case): factories zodiac_dictionary() and the list literal {{"key", value}, ...} (a repeated key keeps its first position
//   and the last value), opAssign (copies), set(key, value) (also int64 and double overloads), bool get(key, out value) (also int64 and double),
//   d[key] (inserts an empty value when the key is missing; on a const dictionary a missing key throws "key \"<key>\" not found"),
//   bool exists(key), bool remove(key), array<string>@ keys() (insertion order), int length(), bool empty(), clear(), string serialize(),
//   bool deserialize(text). zodiac_dictionary_value: opAssign and opHndlAssign from any value or another zodiac_dictionary_value,
//   opConv/opCast to any type, int64 and double opConv. A get (or opConv/opCast) that finds no value, or one that does not read as the out
//   type, leaves the out value at its default: 0, 0.0, false, an empty string, null, or a default-constructed object.
// - Order: positions are 0-based in the order keys(), iteration and serialize() follow, which a new key joins at the back. bool move_by(key,
//   int delta) moves key delta places (negative: towards the front) and returns false, changing nothing, when key is missing, delta is 0 or
//   the move would pass either end; O(|delta|). bool move(key, int index) moves key so that it ends at index and returns false, changing
//   nothing, when key is missing or index is outside [0, length()-1]; a move to the index the key already has returns true. int index_of(key)
//   (-1 when missing) walks from the key towards both ends at once: min(i, length()-1-i) steps. string key_at(int index) walks from the
//   nearer end and throws "index out of range" outside [0, length()-1]. None of them runs script code or allocates.
//   bool key_after(key, string &out next) and key_before(key, string &out previous) give the key's neighbour in O(1) and return false
//   (the out string empty, as AngelScript hands an &out string over) when key is missing or has no neighbour on that side.
//   bool rename(key, new_key) gives key's entry (its value and its position) the name new_key in O(1); false, changing nothing, when key is
//   missing or new_key is another key already; a rename to itself returns true.
// - Sorting: void sort_keys(bool nested=false) orders the keys by their bytes (std::string's order, which is NVGT's string opCmp, so it is
//   array<string>::sort_ascending()'s order); with nested, every dictionary reachable through the values is sorted too, each once, including
//   the elements of array<zodiac_dictionary@> and array<zodiac_dictionary> values. void sort(zodiac_dictionary_less@ less) is a stable
//   bottom-up merge sort by bool less(a_key, a, b_key, b) whose loops are bounded by indices only, so no answer of less (inconsistent, random,
//   stateful) can make it read or write out of range; the dictionary is left as it was when less raises an exception (raised again on the
//   caller's context), is null, or changes the dictionary's set of entries meanwhile.
//   set_sorted(key, value) (also int64 and double) replaces an existing key's value in place, as set does, and inserts a new key before the
//   first key that sorts after it (at the back when none does), so a sorted dictionary stays sorted.
// - zodiac_dictionary_type type_of(key): zdt_missing (-1), zdt_none (an empty value), zdt_bool, zdt_int64 (every integer type and enums),
//   zdt_double (float and double), zdt_string, zdt_dictionary (a zodiac_dictionary, by value or by handle, null handles included), zdt_array
//   (any array<T>) or zdt_object (any other object or handle). O(1), no allocation.
// - clone(): a deep copy. Every zodiac_dictionary and every array<T> of a tag the text format knows that is reachable through the values is
//   copied once, so shared and cyclic structure is copied with its shape (a dictionary holding itself gets a clone holding the clone); other
//   values are copied as opAssign copies them (other objects by value, handles to other types shared). Arrays are deep-copied whether
//   they are held by value or by handle. The dictionaries, arrays and primitive values of the clone are read before any script code can run
//   (the garbage collector's or a copy's), so script code cannot change those; script objects held by value are referenced then and copied
//   last (as opAssign does), so a script destructor run by the collector in between can still change what such a copy holds.
// - keys() and clone() build arrays through the array add-on's public API only.
// - Values: every integer type (and enums) is stored as int64 (uint64 bit for bit), float and double as double, bool as bool; objects as their
//   own copy (a counted reference for handles, null handles included). An empty value (a key made by d[key]) has type id 0. Reading converts
//   between all numeric types and bool (integers wrap, doubles truncate and saturate, NaN reads as 0); an object reads into the same type or,
//   through RefCastObject, into a compatible handle; nothing else converts.
// - Table: entries live in segments that never move (16 entries, then doubling), so a reference returned by d[key] stays valid memory for the
//   dictionary's lifetime; removed entries go to a free list. Keys are chained in insertion order. An open-addressing index (linear probing,
//   power-of-two size, at most half full, backward-shift removal, no tombstones) stores each key's keyed 64-bit hash next to its entry
//   number, so lookups hash the key once, compare hashes before bytes and never allocate. The hash has wyhash's structure keyed by a seed and
//   four secrets drawn per process from the operating system's entropy source (BCryptGenRandom, getrandom/getentropy, /dev/urandom), so keys
//   chosen to collide cannot degrade the table; only slot positions vary between runs, never the order or serialize()'s text.
// - Script code can run inside set, remove, clear, assignment, deserialize and the proxy's assignments; every such operation makes new values
//   before it changes the table and releases old values only after the table is consistent again.
// - serialize(): the `zodiac-dictionary 1` text format, byte-compatible with Zodiac's (tags none, bool, int64, double, string, dictionary,
//   array<T> for T bool, int8, int16, int, int64, uint8, uint16, uint, uint64, float, double, string, dictionary@ and dictionary; nested
//   values of this port's zodiac_dictionary type are written with Zodiac's tags "dictionary", "array<dictionary@>" and "array<dictionary>").
//   Nesting is limited to 100 levels. deserialize() accepts exactly that format and leaves the dictionary unchanged on any malformed input.
// - Errors raise script exceptions on the active context (std::bad_alloc as "out of memory"); no C++ exception reaches AngelScript.
// - Test hooks (namespace zodiac_dictionary_test): uint64 stable_hash(const string&in) is Zodiac's String::hash() (wyhash's public secrets),
//   and index_stats() reports a dictionary's index size and how far its keys sit from their home slots.
#include "../../src/nvgt_plugin.h"
#include <scriptarray.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <locale.h>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#if defined(_WIN32)
extern "C" __declspec(dllimport) long __stdcall BCryptGenRandom(void* algorithm,unsigned char* buffer,unsigned long size,unsigned long flags);
#elif defined(__APPLE__)
#include <sys/random.h>
#include <xlocale.h>
#else
#include <sys/random.h>
#endif

namespace zodiac_dictionary_plugin {
namespace {
// ---- Exception boundary (Zodiac's script_guard.hpp and text.hpp's one_line) ----

bool needs_escape(char c) noexcept
{
const unsigned char byte=static_cast<unsigned char>(c);
return byte<0x20||byte==0x7F;
}
// text with every byte below 0x20 and 0x7F escaped (\n, \r, \t, the rest \xNN in lowercase hex); backslashes and bytes from 0x80 unchanged.
std::string one_line(std::string_view text)
{
const std::size_t escapes=static_cast<std::size_t>(std::count_if(text.begin(),text.end(),needs_escape));
std::string out;
out.reserve(text.size()+escapes*3);
constexpr char digits[]="0123456789abcdef";
for(const char c:text){
if(!needs_escape(c)){
out.push_back(c);
continue;
}
switch(c){
case '\n':out.append("\\n");break;
case '\r':out.append("\\r");break;
case '\t':out.append("\\t");break;
default:{
const unsigned char byte=static_cast<unsigned char>(c);
out.append("\\x");
out.push_back(digits[byte>>4]);
out.push_back(digits[byte&0xF]);
}
}
}
return out;
}
void raise_script_exception(const char* text) noexcept
{
try{
if(asIScriptContext* context=asGetActiveContext())context->SetException(text);
}
catch(...){
}
}
// Must be called inside a catch block: raises the exception being handled as a script exception.
void raise_current_exception() noexcept
{
try{
throw;
}
catch(const std::bad_alloc&){
raise_script_exception("out of memory");
}
catch(const std::exception& error){
try{
raise_script_exception(one_line(error.what()).c_str());
}
catch(...){
raise_script_exception("out of memory");
}
}
catch(...){
raise_script_exception("unknown error");
}
}
// guarded<&f>::call has f's signature, is noexcept, and turns a C++ exception from f into a script exception, returning a value-initialized
// result (or, for an lvalue-reference result, its first argument: the object of the asCALL_CDECL_OBJFIRST functions).
template<auto Function>
struct guarded;
template<class R,class... A,R (*Function)(A...)>
struct guarded<Function> {
static R call(A... args) noexcept
{
try{
return Function(std::forward<A>(args)...);
}
catch(...){
raise_current_exception();
}
if constexpr(std::is_lvalue_reference_v<R>){
return std::get<0>(std::forward_as_tuple(args...));
}else if constexpr(!std::is_void_v<R>){
return R();
}
}
};

// ---- Entropy (Zodiac's platform/entropy.hpp) ----

// Fills size bytes from the operating system's entropy source; false when it fails.
bool fill_entropy(void* out,std::size_t size) noexcept
{
#if defined(_WIN32)
// BCRYPT_USE_SYSTEM_PREFERRED_RNG: no algorithm handle needed. A status of 0 is STATUS_SUCCESS.
return BCryptGenRandom(nullptr,static_cast<unsigned char*>(out),static_cast<unsigned long>(size),0x00000002u)==0;
#elif defined(__APPLE__)
return getentropy(out,size)==0;
#else
auto* bytes=static_cast<unsigned char*>(out);
std::size_t done=0;
while(done<size){
const ssize_t got=getrandom(bytes+done,size-done,0);
if(got<=0)break;
done+=static_cast<std::size_t>(got);
}
if(done==size)return true;
std::FILE* source=std::fopen("/dev/urandom","rb");
if(!source)return false;
const bool ok=std::fread(bytes+done,1,size-done,source)==size-done;
std::fclose(source);
return ok;
#endif
}

// ---- Keyed hash (Zodiac's String::table_hash(): wyhash's structure, every key word drawn per process) ----

struct HashKeys {
std::uint64_t seed;
std::uint64_t secret0;
std::uint64_t secret1;
std::uint64_t secret2;
std::uint64_t secret3;
};
constexpr std::uint64_t hash_seed=0x2D358DCCAA6C78A5u;
constexpr std::uint64_t public_secret0=0xA0761D6478BD642Fu;
constexpr std::uint64_t public_secret1=0xE7037ED1A0B428DBu;
constexpr std::uint64_t public_secret2=0x8EBC6AF09C88C6DBu;
constexpr std::uint64_t public_secret3=0x589965CC75374CC3u;
// The 64x64->128 multiply: a receives the low half, b the high half.
inline void multiply(std::uint64_t& a,std::uint64_t& b) noexcept
{
#if defined(__SIZEOF_INT128__)
const unsigned __int128 product=static_cast<unsigned __int128>(a)*b;
a=static_cast<std::uint64_t>(product);
b=static_cast<std::uint64_t>(product>>64);
#elif defined(_MSC_VER)&&defined(_M_X64)
std::uint64_t high;
a=_umul128(a,b,&high);
b=high;
#elif defined(_MSC_VER)&&defined(_M_ARM64)
const std::uint64_t low=a*b;
b=__umulh(a,b);
a=low;
#else
const std::uint64_t a_low=a&0xFFFFFFFFu,a_high=a>>32,b_low=b&0xFFFFFFFFu,b_high=b>>32;
const std::uint64_t low_low=a_low*b_low,high_low=a_high*b_low,low_high=a_low*b_high,high_high=a_high*b_high;
const std::uint64_t middle=(low_low>>32)+(high_low&0xFFFFFFFFu)+low_high;
a=(middle<<32)|(low_low&0xFFFFFFFFu);
b=high_high+(high_low>>32)+(middle>>32);
#endif
}
inline std::uint64_t mix(std::uint64_t a,std::uint64_t b) noexcept
{
multiply(a,b);
return a^b;
}
inline std::uint64_t byte_swap64(std::uint64_t value) noexcept
{
value=((value&0x00FF00FF00FF00FFu)<<8)|((value>>8)&0x00FF00FF00FF00FFu);
value=((value&0x0000FFFF0000FFFFu)<<16)|((value>>16)&0x0000FFFF0000FFFFu);
return (value<<32)|(value>>32);
}
inline std::uint64_t read64(const unsigned char* p) noexcept
{
std::uint64_t value;
std::memcpy(&value,p,8);
if constexpr(std::endian::native==std::endian::big)value=byte_swap64(value);
return value;
}
inline std::uint64_t read32(const unsigned char* p) noexcept
{
std::uint32_t value;
std::memcpy(&value,p,4);
if constexpr(std::endian::native==std::endian::big)value=static_cast<std::uint32_t>(byte_swap64(value)>>32);
return value;
}
inline std::uint64_t hash_finish(const HashKeys& keys,std::uint64_t a,std::uint64_t b,std::uint64_t seed,std::size_t size) noexcept
{
a^=keys.secret1;
b^=seed;
multiply(a,b);
return mix(a^keys.secret0^size,b^keys.secret1);
}
// The remaining i bytes at p (17 to 48, or 1 to 48 after the lanes) of an input of size bytes, with the state seed.
inline std::uint64_t hash_rest(const HashKeys& keys,const unsigned char* p,std::size_t i,std::uint64_t seed,std::size_t size) noexcept
{
while(i>16){
seed=mix(read64(p)^keys.secret1,read64(p+8)^seed);
i-=16;
p+=16;
}
return hash_finish(keys,read64(p+i-16),read64(p+i-8),seed,size);
}
// Inputs of more than 48 bytes: 48-byte blocks in three lanes while more than 48 bytes remain, then the rest.
std::uint64_t hash_long(const HashKeys& keys,const unsigned char* p,std::size_t size) noexcept
{
std::uint64_t seed=keys.seed;
std::uint64_t see1=seed;
std::uint64_t see2=seed;
std::size_t i=size;
do{
seed=mix(read64(p)^keys.secret1,read64(p+8)^seed);
see1=mix(read64(p+16)^keys.secret2,read64(p+24)^see1);
see2=mix(read64(p+32)^keys.secret3,read64(p+40)^see2);
p+=48;
i-=48;
}while(i>48);
return hash_rest(keys,p,i,seed^see1^see2,size);
}
std::uint64_t hash_over16(const HashKeys& keys,const unsigned char* p,std::size_t size) noexcept
{
if(size>48)return hash_long(keys,p,size);
return hash_rest(keys,p,size,keys.seed,size);
}
inline std::uint64_t keyed_hash(const HashKeys& keys,const char* data,std::size_t size) noexcept
{
const auto* p=reinterpret_cast<const unsigned char*>(data);
if(size>16)return hash_over16(keys,p,size);
std::uint64_t a=0;
std::uint64_t b=0;
if(size>=4){
const std::size_t shift=(size>>3)<<2;
a=(read32(p)<<32)|read32(p+shift);
b=(read32(p+size-4)<<32)|read32(p+size-4-shift);
}else if(size>0){
a=(std::uint64_t{p[0]}<<16)|(std::uint64_t{p[size>>1]}<<8)|p[size-1];
}
return hash_finish(keys,a,b,keys.seed,size);
}
// Zodiac's String::hash() keys (public secrets, fixed seed), and the per-process table keys; both filled by draw_keys() before registration.
HashKeys stable_keys{};
HashKeys table_keys{};
void splitmix_words(std::uint64_t state,std::uint64_t (&words)[5]) noexcept
{
for(std::uint64_t& word:words){
state+=0x9E3779B97F4A7C15u;
std::uint64_t value=state;
value=(value^(value>>30))*0xBF58476D1CE4E5B9u;
value=(value^(value>>27))*0x94D049BB133111EBu;
word=value^(value>>31);
}
}
void draw_keys() noexcept
{
static bool drawn=false;
if(drawn)return;
drawn=true;
stable_keys=HashKeys{hash_seed^mix(hash_seed^public_secret0,public_secret1),public_secret0,public_secret1,public_secret2,public_secret3};
std::uint64_t words[5];
if(!fill_entropy(words,sizeof words)){
// Should the source fail, the clock and the address of a static seed a splitmix64 stream instead (still unknown to scripts, though weaker).
static const char anchor=0;
splitmix_words(static_cast<std::uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count())^static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&anchor)),words);
}
table_keys=HashKeys{words[0],words[1],words[2],words[3],words[4]};
}
inline std::uint64_t table_hash(std::string_view key) noexcept
{
return keyed_hash(table_keys,key.data(),key.size());
}
// a and b hold the same bytes: the length first, then the bytes, compared inline for the short keys tables mostly hold.
inline bool same_text(std::string_view a,std::string_view b) noexcept
{
const std::size_t n=a.size();
if(n!=b.size())return false;
const char* x=a.data();
const char* y=b.data();
if(n>16)return std::memcmp(x,y,n)==0;
auto load64=[](const char* p){std::uint64_t v;std::memcpy(&v,p,8);return v;};
auto load32=[](const char* p){std::uint32_t v;std::memcpy(&v,p,4);return v;};
auto load16=[](const char* p){std::uint16_t v;std::memcpy(&v,p,2);return v;};
if(n>=8)return ((load64(x)^load64(y))|(load64(x+n-8)^load64(y+n-8)))==0;
if(n>=4)return ((load32(x)^load32(y))|(load32(x+n-4)^load32(y+n-4)))==0;
if(n>=2)return ((load16(x)^load16(y))|(load16(x+n-2)^load16(y+n-2)))==0;
return n==0||*x==*y;
}

// ---- Plain aligned allocation (Zodiac's heap.hpp) ----

#if defined(__SANITIZE_ADDRESS__)
constexpr bool under_address_sanitizer=true;
#else
constexpr bool under_address_sanitizer=false;
#endif
void* allocate_aligned(std::size_t size,std::size_t alignment) noexcept
{
return ::operator new(size,std::align_val_t{alignment},std::nothrow);
}
void release_aligned(void* block,std::size_t alignment) noexcept
{
::operator delete(block,std::align_val_t{alignment});
}
void* allocate_zeroed(std::size_t count,std::size_t size) noexcept
{
if(size&&count>std::numeric_limits<std::size_t>::max()/size)return nullptr;
void* block=::operator new(count*size,std::nothrow);
if(block)std::memset(block,0,count*size);
return block;
}
void release_block(void* block) noexcept
{
::operator delete(block);
}
}

// ---- The value type ----

enum class ArrayTag:std::uint8_t {boolean,int8,int16,int32,int64,uint8,uint16,uint32,uint64,float32,float64,string,dictionary_handle,dictionary_object,count};
class Dictionary;
class DictionaryValue;

// Per engine (engine user data): the registered types, and the script-facing functions that need the engine (the factories, reached through
// generic wrappers, and the proxy's methods, bound with this object as their `this` through asCALL_THISCALL_OBJLAST).
struct DictionaryCache {
asIScriptEngine* engine=nullptr;
asITypeInfo* dictionary_type=nullptr;
asITypeInfo* string_type=nullptr;
asITypeInfo* string_array_type=nullptr;
int dictionary_type_id=0;
int value_type_id=0;
int string_type_id=0;
// array<T> of each tag, looked up when deserialize() first needs it.
std::atomic<asITypeInfo*> arrays[static_cast<int>(ArrayTag::count)]={};

asITypeInfo* array_type(ArrayTag tag) noexcept;
Dictionary* make_dictionary() noexcept;
Dictionary* make_from_list(void* list) noexcept;
DictionaryValue& value_assign(const void* ref,int type_id,DictionaryValue* self) noexcept;
DictionaryValue& value_assign_value(const DictionaryValue& other,DictionaryValue* self) noexcept;
DictionaryValue& value_assign_integer(std::int64_t value,DictionaryValue* self) noexcept;
DictionaryValue& value_assign_number(double value,DictionaryValue* self) noexcept;
void value_read(void* out,int type_id,const DictionaryValue* self) noexcept;
std::int64_t value_integer(const DictionaryValue* self) noexcept;
double value_number(const DictionaryValue* self) noexcept;
std::string value_string(const DictionaryValue* self) noexcept;
};

class DictionaryValue {
public:
DictionaryValue() noexcept {payload_.integer=0;}
DictionaryValue(DictionaryValue&& other) noexcept:payload_(other.payload_),type_(other.type_),type_id_(other.type_id_)
{
other.forget();
}
DictionaryValue& operator=(DictionaryValue&& other) noexcept
{
// The old content is released last, after this value holds the new one.
DictionaryValue taken(std::move(other));
swap(taken);
return *this;
}
DictionaryValue(const DictionaryValue&)=delete;
DictionaryValue& operator=(const DictionaryValue&)=delete;
~DictionaryValue()
{
if(type_)release();
}
void swap(DictionaryValue& other) noexcept
{
std::swap(payload_,other.payload_);
std::swap(type_,other.type_);
std::swap(type_id_,other.type_id_);
}
// 0 for an empty value, asTYPEID_INT64, asTYPEID_DOUBLE, asTYPEID_BOOL or an object type id (with its handle flags).
int type_id() const noexcept {return type_id_;}
bool empty() const noexcept {return type_id_==0;}
void* object() const noexcept {return type_?payload_.object:nullptr;}
asITypeInfo* object_type() const noexcept {return type_;}
std::int64_t integer() const noexcept {return payload_.integer;}
double number() const noexcept {return payload_.number;}
bool boolean() const noexcept {return payload_.integer!=0;}
void set_integer(std::int64_t value) noexcept;
void set_number(double value) noexcept;
void set_boolean(bool value) noexcept;
// Takes over one reference to object (counted by the caller) as a value of type_id.
void adopt(void* object,asITypeInfo* type,int type_id) noexcept;
void reset() noexcept;
// Stores a copy of the script value at ref; false after raising a script exception, leaving the value unchanged. Throws std::bad_alloc.
bool assign(const void* ref,int type_id,const DictionaryCache& cache);
bool assign(const DictionaryValue& other,const DictionaryCache& cache);
// Writes the value to out as type_id with the conversions of the contract; false, writing nothing, when it does not convert (the script
// entry points then write the default, see write_default). Throws std::bad_alloc.
bool get(void* out,int type_id,const DictionaryCache& cache) const;
void enum_references(asIScriptEngine* engine) noexcept;
void release_references(asIScriptEngine* engine) noexcept;
private:
friend class Dictionary;
friend class DictionaryCloner;
union Payload {
std::int64_t integer;
double number;
void* object;
};
void forget() noexcept
{
payload_.integer=0;
type_=nullptr;
type_id_=0;
}
void release() noexcept;
bool make(const void* ref,int type_id,const DictionaryCache& cache);
bool make_copy(const DictionaryValue& other,const DictionaryCache& cache);
bool make_object_copy(void* object,asITypeInfo* type,int type_id,const DictionaryCache& cache);
bool snapshot(const DictionaryValue& other,const DictionaryCache& cache);
bool counted_object() const noexcept;

Payload payload_;
asITypeInfo* type_=nullptr;
int type_id_=0;
};

// 64-byte aligned so the fields a lookup reads, which come first, share one cache line. Final: its operator new and delete recycle blocks of
// exactly sizeof(Dictionary) through per-thread caches.
class alignas(64) Dictionary final {
public:
static constexpr int max_depth=100;
static Dictionary* create(DictionaryCache& cache);
explicit Dictionary(DictionaryCache& cache) noexcept;
~Dictionary();
void add_ref() const noexcept;
void release() const noexcept;
int length() const noexcept {return static_cast<int>(live_);}
bool empty() const noexcept {return live_==0;}
bool exists(const std::string& key) const noexcept;
const DictionaryValue* find(std::string_view key) const noexcept;
DictionaryValue* find(std::string_view key) noexcept;
DictionaryValue& at(const std::string& key);
bool set(const std::string& key,const void* ref,int type_id);
void set(const std::string& key,std::int64_t value);
void set(const std::string& key,double value);
void put(const std::string& key,DictionaryValue& value);
// Reads key's value into out as type_id; false when key is missing or its value does not read as type_id, out then holding the default.
bool get(const std::string& key,void* out,int type_id) const;
bool remove(const std::string& key) noexcept;
void clear() noexcept;
bool move_by(const std::string& key,int delta) noexcept;
bool move(const std::string& key,int index) noexcept;
int index_of(const std::string& key) const noexcept;
const std::string* key_at(int index) const noexcept;
bool key_after(const std::string& key,std::string& next) const;
bool key_before(const std::string& key,std::string& previous) const;
bool rename(const std::string& key,const std::string& new_key);
int type_of(const std::string& key) const noexcept;
void sort_keys(bool nested);
void sort(asIScriptFunction* less);
bool set_sorted(const std::string& key,const void* ref,int type_id);
void set_sorted(const std::string& key,std::int64_t value);
void set_sorted(const std::string& key,double value);
Dictionary* clone() const;
CScriptArray* keys() const;
bool assign(const Dictionary& other);
std::string serialize() const;
bool deserialize(std::string_view text);
int ref_count() const noexcept;
void set_gc_flag() noexcept;
bool gc_flag() const noexcept;
void enum_references(asIScriptEngine* engine) noexcept;
void release_all_references(asIScriptEngine* engine) noexcept;
Dictionary(const Dictionary&)=delete;
Dictionary& operator=(const Dictionary&)=delete;
static void* operator new(std::size_t size);
static void operator delete(void* block) noexcept;
private:
friend class DictionaryWriter;
friend class DictionaryReader;
friend class DictionaryCloner;
friend void index_stats(const Dictionary& dictionary,asUINT& size,asUINT& largest,asQWORD& total) noexcept;
struct Entry;
struct Slot {
std::uint64_t hash;
// Entry number plus one; 0 marks an empty slot.
std::uint32_t entry;
std::uint32_t unused;
};
static constexpr int segment_count=27;
// The home slot of a key: the low bits of its keyed hash.
std::uint32_t home(std::uint64_t hash) const noexcept
{
return static_cast<std::uint32_t>(hash)&mask_;
}
Entry& entry(std::uint32_t index) const noexcept;
std::uint32_t find_position(std::string_view key,std::uint64_t hash) const noexcept;
void reserve(std::uint32_t count);
void rehash(std::uint32_t size);
void add_segment();
// Insert a key known to be missing after reserve(1); value receives a stray value found in the reused entry.
std::uint32_t insert_copy(const std::string& key,std::uint64_t hash,DictionaryValue& value);
std::uint32_t insert_new(std::string&& key,std::uint64_t hash,DictionaryValue& value) noexcept;
std::uint32_t take_entry() noexcept;
void place(std::uint32_t index,std::uint64_t hash,DictionaryValue& value) noexcept;
void erase_position(std::uint32_t position) noexcept;
void link_last(std::uint32_t index) noexcept;
void link_before(std::uint32_t index,std::uint32_t at) noexcept;
void link_after(std::uint32_t index,std::uint32_t at) noexcept;
void unlink(std::uint32_t index) noexcept;
std::uint32_t position_of(std::uint32_t index) const noexcept;
std::uint32_t entry_at(std::uint32_t position) const noexcept;
std::uint32_t walk(std::uint32_t index,std::uint32_t steps,bool backward) const noexcept;
void free_entry(std::uint32_t index) noexcept;
void commit(Dictionary& source);
void put_sorted(const std::string& key,DictionaryValue& value);
// Chains the count live entries index_at(0) ... index_at(count-1) (each exactly once) in that order.
template<class IndexAt>
void relink(IndexAt index_at,std::uint32_t count) noexcept;
void sort_own_keys();

// What a lookup reads comes first: the index, its mask, the cache and the segments.
Slot* index_=nullptr;
DictionaryCache* cache_;
std::uint32_t mask_=0;
std::uint32_t live_=0;
Entry* segments_[segment_count]={};
mutable int ref_count_=1;
mutable bool gc_flag_=false;
// Entries [0, used_) have been handed out; the free list holds the removed ones among them.
std::uint32_t used_=0;
std::uint32_t capacity_=0;
std::uint32_t free_count_=0;
std::uint32_t free_;
std::uint32_t first_;
std::uint32_t last_;
std::uint32_t clearing_=0;
};

// Entries are 64-byte aligned (one cache line with MSVC's 32-byte release std::string), so a lookup's key compare and value read touch one line.
struct alignas(64) Dictionary::Entry {
std::string key;
DictionaryValue value;
// Insertion-order links of a live entry (no_entry at the ends); free_mark or pending_mark otherwise.
std::uint32_t prev;
// The next live entry, or the next free entry of the free list.
std::uint32_t next;
};

namespace {
static_assert(sizeof(DictionaryValue)==24,"zodiac_dictionary_value is registered with DictionaryValue's layout");
// Engine user data slot of the cache.
constexpr asPWORD dictionary_cache_slot=0x5A444943;
constexpr std::uint32_t no_entry=0xFFFFFFFFu;
constexpr std::uint32_t free_mark=0xFFFFFFFEu;
// An entry clear() has unlinked and not yet released.
constexpr std::uint32_t pending_mark=0xFFFFFFFDu;
constexpr std::uint32_t first_segment_size=16;
constexpr std::uint32_t min_index_size=16;
constexpr std::uint32_t max_entries=1u<<30;
// Characters of a key a message shows before "...".
constexpr std::size_t max_shown=64;
constexpr std::string_view header="zodiac-dictionary 1";
// The tags the text format writes (Zodiac's names, kept for byte compatibility), and the declarations this port looks the array types up by.
constexpr const char* array_tag_names[]={"array<bool>","array<int8>","array<int16>","array<int>","array<int64>","array<uint8>","array<uint16>","array<uint>","array<uint64>","array<float>","array<double>","array<string>","array<dictionary@>","array<dictionary>"};
constexpr const char* array_type_declarations[]={"array<bool>","array<int8>","array<int16>","array<int>","array<int64>","array<uint8>","array<uint16>","array<uint>","array<uint64>","array<float>","array<double>","array<string>","array<zodiac_dictionary@>","array<zodiac_dictionary>"};
static_assert(std::size(array_tag_names)==static_cast<std::size_t>(ArrayTag::count));
static_assert(std::size(array_type_declarations)==static_cast<std::size_t>(ArrayTag::count));

void* load_pointer(const void* slot) noexcept
{
void* pointer;
std::memcpy(&pointer,slot,sizeof pointer);
return pointer;
}
void store_pointer(void* slot,void* pointer) noexcept
{
std::memcpy(slot,&pointer,sizeof pointer);
}
// What type_of() returns (the script enum zodiac_dictionary_type).
enum ValueKind:int {kind_missing=-1,kind_none,kind_bool,kind_int64,kind_double,kind_string,kind_dictionary,kind_array,kind_object};
// An array of type with count elements, made through the add-on's public API only (no dependency on its private buffer layout); throws
// std::bad_alloc when it cannot be made (the add-on has then raised its own exception on the context).
CScriptArray* sized_array(asITypeInfo* type,asUINT count)
{
CScriptArray* array=CScriptArray::Create(type,count);
if(!array)throw std::bad_alloc();
if(array->GetSize()!=count){
array->Release();
throw std::bad_alloc();
}
return array;
}
// Raises text unless the active context already holds an exception (a failed copy's own) or is being aborted.
void raise_unless_pending(const char* text) noexcept
{
asIScriptContext* context=asGetActiveContext();
if(!context)return;
const asEContextState state=context->GetState();
if(state==asEXECUTION_EXCEPTION||state==asEXECUTION_ABORTED)return;
raise_script_exception(text);
}
// The byte length of the first count UTF-8 characters of text (a character: a byte that is not a continuation byte and the continuation bytes
// after it), or text's length when it has no more.
std::size_t character_prefix(std::string_view text,std::size_t count,bool& cut) noexcept
{
std::size_t characters=0;
for(std::size_t at=0;at<text.size();++at){
if((static_cast<unsigned char>(text[at])&0xC0)==0x80)continue;
if(characters==count){
cut=true;
return at;
}
++characters;
}
cut=false;
return text.size();
}
// "<key>" for messages: one line, at most max_shown characters followed by "...".
std::string shown_key(std::string_view key)
{
const std::string shown=one_line(key);
bool cut=false;
const std::size_t bytes=character_prefix(shown,max_shown,cut);
std::string text;
text.reserve(bytes+5);
text.push_back('"');
text.append(shown,0,bytes);
if(cut)text.append("...");
text.push_back('"');
return text;
}
// A type as scripts write it, templates spelled out ("array<Item@>", where the engine says "Item@[]").
std::string declaration_of(asIScriptEngine* engine,int type_id)
{
const asITypeInfo* type=engine->GetTypeInfoById(type_id);
if(!type||type->GetSubTypeCount()==0){
const char* text=engine->GetTypeDeclaration(type_id,true);
return text?text:"?";
}
std::string text;
if(type_id&asTYPEID_HANDLETOCONST)text.append("const ");
if(const char* space=type->GetNamespace();space&&*space)text.append(space).append("::");
text.append(type->GetName()).push_back('<');
for(asUINT at=0;at<type->GetSubTypeCount();++at){
if(at)text.push_back(',');
text.append(declaration_of(engine,type->GetSubTypeId(at)));
}
text.push_back('>');
if(type_id&asTYPEID_OBJHANDLE)text.push_back('@');
return text;
}
// A string object as the engine allocates value types (asAllocMem), so ReleaseScriptObject frees it.
template<class Text>
void* new_string(Text&& text)
{
void* memory=asAllocMem(sizeof(std::string));
if(!memory)throw std::bad_alloc();
try{
return new(memory) std::string(std::forward<Text>(text));
}
catch(...){
asFreeMem(memory);
throw;
}
}
bool counted_type(const asITypeInfo* type) noexcept
{
const asQWORD flags=type->GetFlags();
return (flags&asOBJ_REF)&&!(flags&asOBJ_NOCOUNT);
}
// Reads a primitive of type_id (an integer type, or an enum's underlying type) as int64; false for other types.
bool read_integer(const void* ref,int type_id,std::int64_t& value) noexcept
{
switch(type_id){
case asTYPEID_INT8:{std::int8_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_INT16:{std::int16_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_INT32:{std::int32_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_INT64:{std::memcpy(&value,ref,sizeof value);return true;}
case asTYPEID_UINT8:{std::uint8_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_UINT16:{std::uint16_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_UINT32:{std::uint32_t v;std::memcpy(&v,ref,sizeof v);value=v;return true;}
case asTYPEID_UINT64:{std::uint64_t v;std::memcpy(&v,ref,sizeof v);value=static_cast<std::int64_t>(v);return true;}
default:return false;
}
}
// A double truncated toward zero into T, saturating at T's limits; NaN is 0.
template<class T>
T saturate(double value) noexcept
{
if(std::isnan(value))return 0;
// 2^digits is the first value above T's maximum, and exact as a double; T's minimum (0 or -2^digits) is exact too.
const double high=std::ldexp(1.0,std::numeric_limits<T>::digits);
const double low=static_cast<double>(std::numeric_limits<T>::min());
if(value>=high)return std::numeric_limits<T>::max();
if(value<=low)return std::numeric_limits<T>::min();
return static_cast<T>(value);
}
template<class T>
void write_number(void* out,std::int64_t integer,double number,bool is_double) noexcept
{
T value;
if constexpr(std::is_floating_point_v<T>){
value=is_double?static_cast<T>(number):static_cast<T>(integer);
}else{
value=is_double?saturate<T>(number):static_cast<T>(integer);
}
std::memcpy(out,&value,sizeof value);
}
// Called only after a get wrote nothing (a missing key, or a value that does not read as type_id), so a read that succeeds pays nothing for
// it. AngelScript hands an &out parameter (and ?&out) over as a temporary of the argument's type and copies it to the caller's variable after
// the call; a primitive temporary is not initialised, so without this the caller would read whatever the stack held. Writes the clean default:
// 0 for every integer type and enum (by its underlying type's size), 0.0 for float and double (all bits zero), false for bool, null for every
// handle. An object out is left as it is: the engine default-constructed the temporary before the call (an empty string, an empty array or
// dictionary, an empty zodiac_dictionary_value), so it already holds its default; a POD value type without a default constructor is the
// exception, its temporary is not constructed, so its bytes are zeroed. Any other type id (void, or a non-enum type that is neither primitive
// nor object) never reaches an &out parameter and has no size this function could know, so it is left untouched rather than written past.
void write_default(void* out,int type_id,const DictionaryCache& cache) noexcept
{
if(type_id&asTYPEID_OBJHANDLE){
store_pointer(out,nullptr);
return;
}
if(type_id&asTYPEID_MASK_OBJECT){
const asITypeInfo* type=cache.engine->GetTypeInfoById(type_id);
if(!type||(type->GetFlags()&(asOBJ_VALUE|asOBJ_POD))!=(asOBJ_VALUE|asOBJ_POD))return;
asEBehaviours kind;
for(asUINT i=0,count=type->GetBehaviourCount();i<count;++i){
const asIScriptFunction* function=type->GetBehaviourByIndex(i,&kind);
if(kind==asBEHAVE_CONSTRUCT&&function&&function->GetParamCount()==0)return;
}
std::memset(out,0,type->GetSize());
return;
}
if(type_id>asTYPEID_DOUBLE){
const asITypeInfo* type=cache.engine->GetTypeInfoById(type_id);
if(!type||!(type->GetFlags()&asOBJ_ENUM))return;
type_id=type->GetUnderlyingTypeId();
}
switch(type_id){
case asTYPEID_BOOL:case asTYPEID_INT8:case asTYPEID_UINT8:std::memset(out,0,1);return;
case asTYPEID_INT16:case asTYPEID_UINT16:std::memset(out,0,2);return;
case asTYPEID_INT32:case asTYPEID_UINT32:case asTYPEID_FLOAT:std::memset(out,0,4);return;
case asTYPEID_INT64:case asTYPEID_UINT64:case asTYPEID_DOUBLE:std::memset(out,0,8);return;
default:return;
}
}
void raise_copy_failure(asIScriptEngine* engine,int type_id) noexcept
{
try{
raise_unless_pending(("cannot copy a value of type "+declaration_of(engine,type_id)).c_str());
}
catch(...){
raise_unless_pending("out of memory");
}
}
}

// ---- DictionaryValue ----

void DictionaryValue::release() noexcept
{
void* object=payload_.object;
asITypeInfo* type=type_;
forget();
if(object)type->GetEngine()->ReleaseScriptObject(object,type);
}

void DictionaryValue::reset() noexcept
{
if(type_)release();
else forget();
}

void DictionaryValue::set_integer(std::int64_t value) noexcept
{
DictionaryValue fresh;
fresh.payload_.integer=value;
fresh.type_id_=asTYPEID_INT64;
swap(fresh);
}

void DictionaryValue::set_number(double value) noexcept
{
DictionaryValue fresh;
fresh.payload_.number=value;
fresh.type_id_=asTYPEID_DOUBLE;
swap(fresh);
}

void DictionaryValue::set_boolean(bool value) noexcept
{
DictionaryValue fresh;
fresh.payload_.integer=value?1:0;
fresh.type_id_=asTYPEID_BOOL;
swap(fresh);
}

void DictionaryValue::adopt(void* object,asITypeInfo* type,int type_id) noexcept
{
DictionaryValue fresh;
fresh.payload_.object=object;
fresh.type_=type;
fresh.type_id_=type_id;
swap(fresh);
}

bool DictionaryValue::counted_object() const noexcept
{
return type_&&!(type_id_&asTYPEID_OBJHANDLE)&&counted_type(type_);
}

bool DictionaryValue::make_object_copy(void* object,asITypeInfo* type,int type_id,const DictionaryCache& cache)
{
void* copy;
if(type==cache.string_type){
copy=new_string(*static_cast<const std::string*>(object));
}else{
// Script code run by the copy may release the original (by changing the dictionary holding it).
const bool counted=counted_type(type);
if(counted)cache.engine->AddRefScriptObject(object,type);
copy=cache.engine->CreateScriptObjectCopy(object,type);
if(counted)cache.engine->ReleaseScriptObject(object,type);
if(!copy){
raise_copy_failure(cache.engine,type_id);
return false;
}
}
payload_.object=copy;
type_=type;
type_id_=type_id;
return true;
}

bool DictionaryValue::make_copy(const DictionaryValue& other,const DictionaryCache& cache)
{
if(!other.type_){
payload_=other.payload_;
type_id_=other.type_id_;
return true;
}
if(other.type_id_&asTYPEID_OBJHANDLE){
if(other.payload_.object)cache.engine->AddRefScriptObject(other.payload_.object,other.type_);
payload_=other.payload_;
type_=other.type_;
type_id_=other.type_id_;
return true;
}
return make_object_copy(other.payload_.object,other.type_,other.type_id_,cache);
}

bool DictionaryValue::snapshot(const DictionaryValue& other,const DictionaryCache& cache)
{
if(!other.counted_object())return make_copy(other,cache);
cache.engine->AddRefScriptObject(other.payload_.object,other.type_);
payload_=other.payload_;
type_=other.type_;
type_id_=other.type_id_;
return true;
}

bool DictionaryValue::make(const void* ref,int type_id,const DictionaryCache& cache)
{
if(!(type_id&asTYPEID_MASK_OBJECT)){
switch(type_id){
case asTYPEID_VOID:
// The null literal: an empty value.
return true;
case asTYPEID_BOOL:{
bool value;
std::memcpy(&value,ref,sizeof value);
payload_.integer=value?1:0;
type_id_=asTYPEID_BOOL;
return true;
}
case asTYPEID_FLOAT:{
float value;
std::memcpy(&value,ref,sizeof value);
payload_.number=value;
type_id_=asTYPEID_DOUBLE;
return true;
}
case asTYPEID_DOUBLE:
std::memcpy(&payload_.number,ref,sizeof payload_.number);
type_id_=asTYPEID_DOUBLE;
return true;
default:
break;
}
std::int64_t value=0;
if(!read_integer(ref,type_id,value)){
// An enum: its underlying integer type.
asITypeInfo* type=cache.engine->GetTypeInfoById(type_id);
if(!type||!read_integer(ref,type->GetUnderlyingTypeId(),value)){
raise_script_exception(("cannot store a value of type "+declaration_of(cache.engine,type_id)).c_str());
return false;
}
}
payload_.integer=value;
type_id_=asTYPEID_INT64;
return true;
}
if(type_id==cache.value_type_id)return make_copy(*static_cast<const DictionaryValue*>(ref),cache);
asITypeInfo* type=cache.engine->GetTypeInfoById(type_id);
if(type_id&asTYPEID_OBJHANDLE){
void* object=load_pointer(ref);
if(object)cache.engine->AddRefScriptObject(object,type);
payload_.object=object;
type_=type;
type_id_=type_id;
return true;
}
return make_object_copy(const_cast<void*>(ref),type,type_id,cache);
}

bool DictionaryValue::assign(const void* ref,int type_id,const DictionaryCache& cache)
{
DictionaryValue fresh;
if(!fresh.make(ref,type_id,cache))return false;
swap(fresh);
return true;
}

bool DictionaryValue::assign(const DictionaryValue& other,const DictionaryCache& cache)
{
if(this==&other)return true;
DictionaryValue fresh;
if(!fresh.make_copy(other,cache))return false;
swap(fresh);
return true;
}

bool DictionaryValue::get(void* out,int type_id,const DictionaryCache& cache) const
{
if(type_id&asTYPEID_OBJHANDLE){
if(!type_)return false;
// A handle to a const object only reads into a handle to const.
if((type_id_&asTYPEID_HANDLETOCONST)&&!(type_id&asTYPEID_HANDLETOCONST))return false;
void* result=nullptr;
if(payload_.object){
cache.engine->RefCastObject(payload_.object,type_,cache.engine->GetTypeInfoById(type_id),&result);
if(!result)return false;
}
store_pointer(out,result);
return true;
}
if(type_id&asTYPEID_MASK_OBJECT){
if(type_id==cache.value_type_id)return static_cast<DictionaryValue*>(out)->assign(*this,cache);
if(!type_||!payload_.object)return false;
if((type_id_&~(asTYPEID_OBJHANDLE|asTYPEID_HANDLETOCONST))!=type_id)return false;
if(type_==cache.string_type){
*static_cast<std::string*>(out)=*static_cast<const std::string*>(payload_.object);
return true;
}
// The object's opAssign may run script code that releases this value: the object is held meanwhile.
void* object=payload_.object;
asITypeInfo* type=type_;
const bool counted=counted_type(type);
if(counted)cache.engine->AddRefScriptObject(object,type);
const int result=cache.engine->AssignScriptObject(out,object,type);
if(counted)cache.engine->ReleaseScriptObject(object,type);
return result>=0;
}
if(type_||type_id_==0)return false;
int target=type_id;
if(target>asTYPEID_DOUBLE){
asITypeInfo* type=cache.engine->GetTypeInfoById(target);
if(!type||!(type->GetFlags()&asOBJ_ENUM))return false;
target=type->GetUnderlyingTypeId();
}
const bool is_double=type_id_==asTYPEID_DOUBLE;
const std::int64_t integer=payload_.integer;
const double number=payload_.number;
switch(target){
case asTYPEID_BOOL:{
const bool value=is_double?number!=0:integer!=0;
std::memcpy(out,&value,sizeof value);
return true;
}
case asTYPEID_INT8:write_number<std::int8_t>(out,integer,number,is_double);return true;
case asTYPEID_INT16:write_number<std::int16_t>(out,integer,number,is_double);return true;
case asTYPEID_INT32:write_number<std::int32_t>(out,integer,number,is_double);return true;
case asTYPEID_INT64:write_number<std::int64_t>(out,integer,number,is_double);return true;
case asTYPEID_UINT8:write_number<std::uint8_t>(out,integer,number,is_double);return true;
case asTYPEID_UINT16:write_number<std::uint16_t>(out,integer,number,is_double);return true;
case asTYPEID_UINT32:write_number<std::uint32_t>(out,integer,number,is_double);return true;
case asTYPEID_UINT64:write_number<std::uint64_t>(out,integer,number,is_double);return true;
case asTYPEID_FLOAT:write_number<float>(out,integer,number,is_double);return true;
case asTYPEID_DOUBLE:write_number<double>(out,integer,number,is_double);return true;
default:return false;
}
}

void DictionaryValue::enum_references(asIScriptEngine* engine) noexcept
{
if(!type_||!payload_.object)return;
const asQWORD flags=type_->GetFlags();
if(flags&asOBJ_VALUE){
// Value types only hold references when they are garbage collected themselves.
if(flags&asOBJ_GC)engine->ForwardGCEnumReferences(payload_.object,type_);
return;
}
engine->GCEnumCallback(payload_.object);
}

void DictionaryValue::release_references(asIScriptEngine*) noexcept
{
reset();
}

// ---- Dictionary: storage ----

namespace {
// Per-thread caches of the blocks a small dictionary is made of: the Dictionary object, its first segment and an index of min_index_size or
// twice that many slots (up to 16 keys), so a script that makes and drops small dictionaries in a loop never reaches the C heap for them. Any
// thread may free any dictionary: a block goes to the cache of the thread that frees it. Under AddressSanitizer the caches step aside.
constexpr bool dictionary_cache_on=!under_address_sanitizer;
constexpr int dictionary_block_limit=16;
constexpr std::size_t entry_alignment=64;
enum class DictionaryBlock {object,segment,small_index,index,count};
constexpr int dictionary_block_kinds=static_cast<int>(DictionaryBlock::count);
// Trivially destructible members, so the caches stay usable after the thread's cache is destroyed (dictionaries freed by later destructors).
struct DictionaryBlocks {
void* blocks[dictionary_block_kinds][dictionary_block_limit];
int counts[dictionary_block_kinds];
~DictionaryBlocks();
};
thread_local bool dictionary_blocks_closed=false;
thread_local DictionaryBlocks dictionary_blocks{};
void release_dictionary_block(DictionaryBlock kind,void* block) noexcept
{
switch(kind){
case DictionaryBlock::object:
release_aligned(block,alignof(Dictionary));
break;
case DictionaryBlock::segment:
release_aligned(block,entry_alignment);
break;
default:
release_block(block);
break;
}
}
DictionaryBlocks::~DictionaryBlocks()
{
dictionary_blocks_closed=true;
for(int kind=0;kind<dictionary_block_kinds;++kind){
while(counts[kind]>0)release_dictionary_block(static_cast<DictionaryBlock>(kind),blocks[kind][--counts[kind]]);
}
}
// A cached block of kind, or nullptr.
void* take_dictionary_block(DictionaryBlock kind) noexcept
{
if(!dictionary_cache_on||dictionary_blocks_closed)return nullptr;
DictionaryBlocks& cache=dictionary_blocks;
int& count=cache.counts[static_cast<int>(kind)];
return count>0?cache.blocks[static_cast<int>(kind)][--count]:nullptr;
}
// Caches block, or releases it when the cache is full or closed.
void give_dictionary_block(DictionaryBlock kind,void* block) noexcept
{
if(dictionary_cache_on&&!dictionary_blocks_closed){
DictionaryBlocks& cache=dictionary_blocks;
int& count=cache.counts[static_cast<int>(kind)];
if(count<dictionary_block_limit){
cache.blocks[static_cast<int>(kind)][count++]=block;
return;
}
}
release_dictionary_block(kind,block);
}
// The cache that holds an index of size slots, if any.
inline bool cached_index(std::uint32_t size,DictionaryBlock& kind) noexcept
{
if(size==min_index_size)kind=DictionaryBlock::small_index;
else if(size==2*min_index_size)kind=DictionaryBlock::index;
else return false;
return true;
}
void release_index(void* index,std::uint32_t size) noexcept
{
if(!index)return;
DictionaryBlock kind{};
if(cached_index(size,kind))give_dictionary_block(kind,index);
else release_block(index);
}
}

Dictionary::Dictionary(DictionaryCache& cache) noexcept:cache_(&cache),free_(no_entry),first_(no_entry),last_(no_entry)
{
static_assert(sizeof(Slot)==16&&alignof(Entry)==entry_alignment&&sizeof(Entry)%entry_alignment==0);
}

Dictionary::~Dictionary()
{
// Nothing can reach a dictionary being destroyed, so the values are released in place.
release_index(index_,index_?mask_+1:0);
for(int segment=0;segment<segment_count&&segments_[segment];++segment){
Entry* block=segments_[segment];
const std::uint32_t size=first_segment_size<<segment;
for(std::uint32_t at=0;at<size;++at)block[at].~Entry();
if(segment==0)give_dictionary_block(DictionaryBlock::segment,block);
else release_aligned(block,alignof(Entry));
}
}

void* Dictionary::operator new(std::size_t size)
{
if(size==sizeof(Dictionary)){
if(void* block=take_dictionary_block(DictionaryBlock::object))return block;
}
void* block=allocate_aligned(size,alignof(Dictionary));
if(!block)throw std::bad_alloc();
return block;
}

void Dictionary::operator delete(void* block) noexcept
{
// Every Dictionary is sizeof(Dictionary) (the class is final), so every block fits the cache.
if(block)give_dictionary_block(DictionaryBlock::object,block);
}

Dictionary* Dictionary::create(DictionaryCache& cache)
{
auto* dictionary=new Dictionary(cache);
cache.engine->NotifyGarbageCollectorOfNewObject(dictionary,cache.dictionary_type);
return dictionary;
}

void Dictionary::add_ref() const noexcept
{
gc_flag_=false;
asAtomicInc(ref_count_);
}

void Dictionary::release() const noexcept
{
gc_flag_=false;
if(asAtomicDec(ref_count_)==0)delete const_cast<Dictionary*>(this);
}

Dictionary::Entry& Dictionary::entry(std::uint32_t index) const noexcept
{
// Segment s holds first_segment_size << s entries, starting at first_segment_size * (2^s - 1).
const unsigned segment=static_cast<unsigned>(std::bit_width((index/first_segment_size)+1))-1;
return segments_[segment][index-first_segment_size*((1u<<segment)-1)];
}

void Dictionary::add_segment()
{
const unsigned segment=static_cast<unsigned>(std::bit_width((capacity_/first_segment_size)+1))-1;
if(segment>=static_cast<unsigned>(segment_count))throw std::bad_alloc();
const std::uint32_t size=first_segment_size<<segment;
auto* block=static_cast<Entry*>(segment==0?take_dictionary_block(DictionaryBlock::segment):nullptr);
if(!block)block=static_cast<Entry*>(allocate_aligned(sizeof(Entry)*size,alignof(Entry)));
if(!block)throw std::bad_alloc();
for(std::uint32_t at=0;at<size;++at)new(block+at) Entry{std::string(),DictionaryValue(),free_mark,no_entry};
segments_[segment]=block;
capacity_+=size;
}

void Dictionary::rehash(std::uint32_t size)
{
Slot* slots=nullptr;
DictionaryBlock kind{};
if(cached_index(size,kind)){
if(void* block=take_dictionary_block(kind)){
std::memset(block,0,std::size_t{size}*sizeof(Slot));
slots=static_cast<Slot*>(block);
}
}
if(!slots)slots=static_cast<Slot*>(allocate_zeroed(size,sizeof(Slot)));
if(!slots)throw std::bad_alloc();
Slot* const old=index_;
const std::uint32_t old_size=old?mask_+1:0;
// The new mask is in place before the slots move, so home() places them in the new index (by their stored hashes, never rehashing a key).
index_=slots;
mask_=size-1;
for(std::uint32_t at=0;at<old_size;++at){
const Slot& slot=old[at];
if(!slot.entry)continue;
std::uint32_t position=home(slot.hash);
while(slots[position].entry)position=(position+1)&mask_;
slots[position]=slot;
}
release_index(old,old_size);
}

void Dictionary::reserve(std::uint32_t count)
{
const std::uint64_t needed=std::uint64_t{live_}+count;
if(needed>max_entries)throw std::bad_alloc();
// The index stays at most half full.
const std::uint64_t size=index_?std::uint64_t{mask_}+1:0;
if(needed*2>size){
std::uint64_t grown=size?size*2:min_index_size;
while(grown<needed*2)grown*=2;
rehash(static_cast<std::uint32_t>(grown));
}
while(std::uint64_t{capacity_}-used_+free_count_<count)add_segment();
}

std::uint32_t Dictionary::find_position(std::string_view key,std::uint64_t hash) const noexcept
{
if(!index_)return no_entry;
for(std::uint32_t position=home(hash);;position=(position+1)&mask_){
const Slot& slot=index_[position];
if(!slot.entry)return no_entry;
if(slot.hash==hash&&same_text(entry(slot.entry-1).key,key))return position;
}
}

void Dictionary::link_last(std::uint32_t index) noexcept
{
Entry& item=entry(index);
item.prev=last_;
item.next=no_entry;
if(last_!=no_entry)entry(last_).next=index;
else first_=index;
last_=index;
}

void Dictionary::unlink(std::uint32_t index) noexcept
{
Entry& item=entry(index);
if(item.prev!=no_entry)entry(item.prev).next=item.next;
else first_=item.next;
if(item.next!=no_entry)entry(item.next).prev=item.prev;
else last_=item.prev;
}

void Dictionary::link_before(std::uint32_t index,std::uint32_t at) noexcept
{
Entry& item=entry(index);
Entry& after=entry(at);
item.prev=after.prev;
item.next=at;
if(after.prev!=no_entry)entry(after.prev).next=index;
else first_=index;
after.prev=index;
}

void Dictionary::link_after(std::uint32_t index,std::uint32_t at) noexcept
{
Entry& item=entry(index);
Entry& before=entry(at);
item.next=before.next;
item.prev=at;
if(before.next!=no_entry)entry(before.next).prev=index;
else last_=index;
before.next=index;
}

std::uint32_t Dictionary::position_of(std::uint32_t index) const noexcept
{
// Two independent chains, one per direction, so their loads overlap; the first to run out says where the entry is.
const Entry& item=entry(index);
std::uint32_t back=item.prev;
std::uint32_t ahead=item.next;
for(std::uint32_t steps=0;;++steps){
if(back==no_entry)return steps;
if(ahead==no_entry)return live_-1-steps;
back=entry(back).prev;
ahead=entry(ahead).next;
}
}

std::uint32_t Dictionary::walk(std::uint32_t index,std::uint32_t steps,bool backward) const noexcept
{
if(backward){
while(steps--&&index!=no_entry)index=entry(index).prev;
}else{
while(steps--&&index!=no_entry)index=entry(index).next;
}
return index;
}

std::uint32_t Dictionary::entry_at(std::uint32_t position) const noexcept
{
const std::uint32_t from_back=live_-1-position;
return position<=from_back?walk(first_,position,false):walk(last_,from_back,true);
}

bool Dictionary::move_by(const std::string& key,int delta) noexcept
{
if(delta==0)return false;
const std::uint32_t found=find_position(key,table_hash(key));
if(found==no_entry)return false;
const std::uint32_t index=index_[found].entry-1;
const bool backward=delta<0;
// |delta| without overflow at INT_MIN; a move past either end needs more places than there are other keys.
const std::uint64_t places=backward?std::uint64_t{0}-static_cast<std::uint64_t>(static_cast<std::int64_t>(delta)):static_cast<std::uint64_t>(delta);
if(places>=live_)return false;
const std::uint32_t at=walk(index,static_cast<std::uint32_t>(places),backward);
if(at==no_entry)return false;
unlink(index);
if(backward)link_before(index,at);
else link_after(index,at);
return true;
}

bool Dictionary::move(const std::string& key,int index) noexcept
{
if(index<0||static_cast<std::uint32_t>(index)>=live_)return false;
const std::uint32_t found=find_position(key,table_hash(key));
if(found==no_entry)return false;
const std::uint32_t item=index_[found].entry-1;
const std::uint32_t target=static_cast<std::uint32_t>(index);
const std::uint32_t from=position_of(item);
if(from==target)return true;
// The entry now at target: from the key itself or from the nearer end, whichever walk is shorter.
const bool backward=target<from;
const std::uint32_t distance=backward?from-target:target-from;
const std::uint32_t from_end=std::min(target,live_-1-target);
const std::uint32_t at=distance<=from_end?walk(item,distance,backward):entry_at(target);
unlink(item);
// Moving back, the key goes before the entry at target; moving on, that entry slides back one place and the key follows it.
if(backward)link_before(item,at);
else link_after(item,at);
return true;
}

int Dictionary::index_of(const std::string& key) const noexcept
{
const std::uint32_t found=find_position(key,table_hash(key));
return found==no_entry?-1:static_cast<int>(position_of(index_[found].entry-1));
}

const std::string* Dictionary::key_at(int index) const noexcept
{
if(index<0||static_cast<std::uint32_t>(index)>=live_)return nullptr;
return &entry(entry_at(static_cast<std::uint32_t>(index))).key;
}

void Dictionary::free_entry(std::uint32_t index) noexcept
{
Entry& item=entry(index);
item.prev=free_mark;
item.next=free_;
free_=index;
++free_count_;
}

std::uint32_t Dictionary::take_entry() noexcept
{
if(free_!=no_entry){
const std::uint32_t index=free_;
free_=entry(index).next;
--free_count_;
return index;
}
return used_++;
}

void Dictionary::place(std::uint32_t index,std::uint64_t hash,DictionaryValue& value) noexcept
{
Entry& item=entry(index);
// A value written through a stale reference after this entry was removed comes back to the caller for release.
item.value.swap(value);
link_last(index);
std::uint32_t position=home(hash);
while(index_[position].entry)position=(position+1)&mask_;
index_[position]=Slot{hash,index+1,0};
++live_;
}

std::uint32_t Dictionary::insert_copy(const std::string& key,std::uint64_t hash,DictionaryValue& value)
{
// The key is copied into the entry take_entry() hands out next before it is taken, so a failed copy (std::bad_alloc) changes nothing; a
// reused entry keeps the capacity of its old key (cleared on removal), so a key that fits is copied without allocating.
const std::uint32_t index=free_!=no_entry?free_:used_;
entry(index).key.assign(key);
take_entry();
place(index,hash,value);
return index;
}

std::uint32_t Dictionary::insert_new(std::string&& key,std::uint64_t hash,DictionaryValue& value) noexcept
{
const std::uint32_t index=take_entry();
entry(index).key=std::move(key);
place(index,hash,value);
return index;
}

void Dictionary::erase_position(std::uint32_t position) noexcept
{
// Backward shift: every later slot of the probe run that may move into the hole does, so no tombstones are needed.
std::uint32_t hole=position;
for(std::uint32_t next=(hole+1)&mask_;index_[next].entry;next=(next+1)&mask_){
const std::uint32_t start=home(index_[next].hash);
if(((next-start)&mask_)>=((next-hole)&mask_)){
index_[hole]=index_[next];
hole=next;
}
}
index_[hole]=Slot{};
}

// ---- Dictionary: operations ----

bool Dictionary::exists(const std::string& key) const noexcept
{
return find_position(key,table_hash(key))!=no_entry;
}

const DictionaryValue* Dictionary::find(std::string_view key) const noexcept
{
const std::uint32_t position=find_position(key,table_hash(key));
return position==no_entry?nullptr:&entry(index_[position].entry-1).value;
}

DictionaryValue* Dictionary::find(std::string_view key) noexcept
{
const std::uint32_t position=find_position(key,table_hash(key));
return position==no_entry?nullptr:&entry(index_[position].entry-1).value;
}

void Dictionary::put(const std::string& key,DictionaryValue& value)
{
const std::uint64_t hash=table_hash(key);
const std::uint32_t position=find_position(key,hash);
if(position!=no_entry){
entry(index_[position].entry-1).value.swap(value);
return;
}
reserve(1);
insert_copy(key,hash,value);
}

DictionaryValue& Dictionary::at(const std::string& key)
{
const std::uint64_t hash=table_hash(key);
const std::uint32_t position=find_position(key,hash);
if(position!=no_entry)return entry(index_[position].entry-1).value;
reserve(1);
DictionaryValue stray;
const std::uint32_t index=insert_copy(key,hash,stray);
return entry(index).value;
}

bool Dictionary::set(const std::string& key,const void* ref,int type_id)
{
DictionaryValue fresh;
if(!fresh.make(ref,type_id,*cache_))return false;
// fresh receives the previous value, released when it goes out of scope.
put(key,fresh);
return true;
}

void Dictionary::set(const std::string& key,std::int64_t value)
{
DictionaryValue fresh;
fresh.set_integer(value);
put(key,fresh);
}

void Dictionary::set(const std::string& key,double value)
{
DictionaryValue fresh;
fresh.set_number(value);
put(key,fresh);
}

bool Dictionary::get(const std::string& key,void* out,int type_id) const
{
const DictionaryValue* value=find(key);
if(value&&value->get(out,type_id,*cache_))return true;
write_default(out,type_id,*cache_);
return false;
}

bool Dictionary::remove(const std::string& key) noexcept
{
const std::uint32_t position=find_position(key,table_hash(key));
if(position==no_entry)return false;
const std::uint32_t index=index_[position].entry-1;
erase_position(position);
unlink(index);
Entry& item=entry(index);
// The key keeps its capacity for the entry's next key; releasing it runs no script code.
item.key.clear();
DictionaryValue old_value(std::move(item.value));
free_entry(index);
--live_;
// The old value is released here, after the table is consistent.
return true;
}

void Dictionary::clear() noexcept
{
// First every entry is unlinked, so script code run by the releases below finds an empty, consistent dictionary (and may fill it again);
// the unlinked entries are marked pending and released one by one.
if(index_&&live_)std::memset(index_,0,(std::size_t{mask_}+1)*sizeof(Slot));
for(std::uint32_t index=first_;index!=no_entry;){
Entry& item=entry(index);
const std::uint32_t next=item.next;
item.prev=pending_mark;
item.next=no_entry;
item.key.clear();
index=next;
}
first_=no_entry;
last_=no_entry;
live_=0;
++clearing_;
const std::uint32_t end=used_;
for(std::uint32_t index=0;index<end;++index){
Entry& item=entry(index);
if(item.prev==pending_mark){
DictionaryValue old(std::move(item.value));
free_entry(index);
}else if(item.prev==free_mark&&!item.value.empty()){
DictionaryValue stray(std::move(item.value));
}
// A nested clear() (run by a release) handles the pending entries it finds the same way.
}
if(--clearing_==0&&live_==0){
// Start again from the first entry, unless a value was written through a stale reference meanwhile.
for(std::uint32_t index=0;index<used_;++index){
if(!entry(index).value.empty())return;
}
used_=0;
free_=no_entry;
free_count_=0;
}
}

CScriptArray* Dictionary::keys() const
{
CScriptArray* result=sized_array(cache_->string_array_type,live_);
try{
asUINT at=0;
for(std::uint32_t index=first_;index!=no_entry;index=entry(index).next)*static_cast<std::string*>(result->At(at++))=entry(index).key;
}
catch(...){
result->Release();
throw;
}
return result;
}

void Dictionary::commit(Dictionary& source)
{
reserve(source.live_);
// Past clear(), a bad_alloc from reserve(1) can leave the content partly replaced; "unchanged" covers malformed input only.
clear();
for(std::uint32_t index=source.first_;index!=no_entry;index=source.entry(index).next){
Entry& item=source.entry(index);
const std::uint64_t hash=table_hash(item.key);
DictionaryValue value(std::move(item.value));
// Script code run by clear() or by an earlier release may have stored this key again.
const std::uint32_t position=find_position(item.key,hash);
if(position!=no_entry){
entry(index_[position].entry-1).value.swap(value);
}else{
reserve(1);
insert_new(std::move(item.key),hash,value);
}
}
}

bool Dictionary::assign(const Dictionary& other)
{
if(this==&other)return true;
// A snapshot of other without running script code; script objects stored by value are held by reference and copied afterwards, when
// script code changing other can no longer affect the copy.
Dictionary copy(*cache_);
copy.reserve(other.live_);
for(std::uint32_t index=other.first_;index!=no_entry;index=other.entry(index).next){
const Entry& item=other.entry(index);
DictionaryValue value;
if(!value.snapshot(item.value,*cache_))return false;
copy.insert_copy(item.key,table_hash(item.key),value);
}
for(std::uint32_t index=copy.first_;index!=no_entry;index=copy.entry(index).next){
DictionaryValue& value=copy.entry(index).value;
if(!value.counted_object())continue;
DictionaryValue fresh;
if(!fresh.make_object_copy(value.payload_.object,value.type_,value.type_id_,*cache_))return false;
value.swap(fresh);
}
commit(copy);
return true;
}

int Dictionary::ref_count() const noexcept
{
return ref_count_;
}

void Dictionary::set_gc_flag() noexcept
{
gc_flag_=true;
}

bool Dictionary::gc_flag() const noexcept
{
return gc_flag_;
}

void Dictionary::enum_references(asIScriptEngine* engine) noexcept
{
// Every entry, free ones included: a value written through a stale reference is still held.
for(int segment=0;segment<segment_count&&segments_[segment];++segment){
Entry* block=segments_[segment];
const std::uint32_t size=first_segment_size<<segment;
for(std::uint32_t at=0;at<size;++at)block[at].value.enum_references(engine);
}
}

void Dictionary::release_all_references(asIScriptEngine*) noexcept
{
clear();
}

// Test hook: the index size, and the largest and total distance of the keys from their home slots.
void index_stats(const Dictionary& dictionary,asUINT& size,asUINT& largest,asQWORD& total) noexcept
{
size=dictionary.index_?dictionary.mask_+1:0;
largest=0;
total=0;
for(asUINT at=0;at<size;++at){
const Dictionary::Slot& slot=dictionary.index_[at];
if(!slot.entry)continue;
const std::uint32_t distance=(at-dictionary.home(slot.hash))&dictionary.mask_;
largest=std::max<asUINT>(largest,distance);
total+=distance;
}
}

// ---- Text format ----

namespace {
void append_integer(std::string& out,std::int64_t value)
{
char digits[24];
out.append(digits,std::to_chars(digits,digits+sizeof digits,value).ptr);
}
void append_unsigned(std::string& out,std::uint64_t value)
{
char digits[24];
out.append(digits,std::to_chars(digits,digits+sizeof digits,value).ptr);
}
// Shortest round-trip text (std::to_chars without a format: fixed or scientific, whichever is shorter, fixed on a tie), inf, -inf or nan.
template<class T>
void append_floating(std::string& out,T value)
{
if(std::isnan(value)){
out.append("nan");
return;
}
if(std::isinf(value)){
out.append(value<0?"-inf":"inf");
return;
}
char digits[64];
out.append(digits,std::to_chars(digits,digits+sizeof digits,value).ptr);
}
void append_quoted(std::string& out,std::string_view text)
{
constexpr char hex[]="0123456789abcdef";
out.push_back('"');
std::size_t run=0;
for(std::size_t at=0;at<text.size();++at){
const auto byte=static_cast<unsigned char>(text[at]);
if(byte>=0x20&&byte!=0x7F&&byte!='"'&&byte!='\\')continue;
out.append(text.substr(run,at-run));
run=at+1;
switch(byte){
case '"':out.append("\\\"");break;
case '\\':out.append("\\\\");break;
case '\n':out.append("\\n");break;
case '\r':out.append("\\r");break;
case '\t':out.append("\\t");break;
default:
out.append("\\x");
out.push_back(hex[byte>>4]);
out.push_back(hex[byte&0xF]);
break;
}
}
out.append(text.substr(run));
out.push_back('"');
}
int hex_digit(char c) noexcept
{
if(c>='0'&&c<='9')return c-'0';
if(c>='a'&&c<='f')return c-'a'+10;
if(c>='A'&&c<='F')return c-'A'+10;
return -1;
}
// Reads "<text>" from the front of rest into out and drops it from rest.
bool read_quoted(std::string_view& rest,std::string& out)
{
if(rest.empty()||rest[0]!='"')return false;
std::string bytes;
std::size_t at=1;
for(;;){
if(at>=rest.size())return false;
const auto byte=static_cast<unsigned char>(rest[at]);
if(byte=='"')break;
if(byte<0x20||byte==0x7F)return false;
if(byte!='\\'){
const std::size_t start=at;
while(at<rest.size()){
const auto next=static_cast<unsigned char>(rest[at]);
if(next=='"'||next=='\\'||next<0x20||next==0x7F)break;
++at;
}
bytes.append(rest.substr(start,at-start));
continue;
}
if(at+1>=rest.size())return false;
switch(rest[at+1]){
case '"':bytes.push_back('"');break;
case '\\':bytes.push_back('\\');break;
case 'n':bytes.push_back('\n');break;
case 'r':bytes.push_back('\r');break;
case 't':bytes.push_back('\t');break;
case 'x':{
if(at+3>=rest.size())return false;
const int high=hex_digit(rest[at+2]);
const int low=hex_digit(rest[at+3]);
if(high<0||low<0)return false;
bytes.push_back(static_cast<char>(high*16+low));
at+=2;
break;
}
default:return false;
}
at+=2;
}
out=std::move(bytes);
rest.remove_prefix(at+1);
return true;
}
template<class T>
bool read_whole_integer(std::string_view text,T& value) noexcept
{
const char* end=text.data()+text.size();
const std::from_chars_result result=std::from_chars(text.data(),end,value);
return result.ec==std::errc{}&&result.ptr==end&&!text.empty();
}
inline bool is_digit(char c) noexcept
{
return static_cast<unsigned char>(c-'0')<10;
}
// Zodiac's String::to_number grammar: [+-] digits [. digits] [e [+-] digits], digits on at least one side of the point, nothing else.
bool number_grammar(std::string_view text) noexcept
{
const char* p=text.data();
const char* end=p+text.size();
if(p<end&&(*p=='+'||*p=='-'))++p;
bool any_digit=false;
for(;p<end&&is_digit(*p);++p)any_digit=true;
if(p<end&&*p=='.'){
for(++p;p<end&&is_digit(*p);++p)any_digit=true;
}
if(!any_digit)return false;
if(p<end&&(*p=='e'||*p=='E')){
++p;
if(p<end&&(*p=='+'||*p=='-'))++p;
if(p==end||!is_digit(*p))return false;
while(p<end&&is_digit(*p))++p;
}
return p==end;
}
// Correctly rounded conversion of text that matched the grammar: std::from_chars, and the C locale's strtod where from_chars reports a
// result out of range (overflow to infinity and underflow, as strtod rounds them, which is what Zodiac's reader gives).
double convert_number(std::string_view text) noexcept
{
const char* first=text.data()+(text[0]=='+'?1:0);
const char* last=text.data()+text.size();
double value=0;
const std::from_chars_result result=std::from_chars(first,last,value,std::chars_format::general);
if(result.ec==std::errc{}&&result.ptr==last)return value;
const std::string terminated(text);
#if defined(_WIN32)
static const _locale_t c_locale=_create_locale(LC_ALL,"C");
return _strtod_l(terminated.c_str(),nullptr,c_locale);
#else
static const locale_t c_locale=newlocale(LC_ALL_MASK,"C",static_cast<locale_t>(0));
return strtod_l(terminated.c_str(),nullptr,c_locale);
#endif
}
bool read_double(std::string_view text,double& value)
{
if(text=="inf"){
value=std::numeric_limits<double>::infinity();
return true;
}
if(text=="-inf"){
value=-std::numeric_limits<double>::infinity();
return true;
}
if(text=="nan"){
value=std::numeric_limits<double>::quiet_NaN();
return true;
}
// Only the writer's own forms: no sign but '-', digits first.
if(text.empty()||!(text[0]=='-'||(text[0]>='0'&&text[0]<='9')))return false;
if(!number_grammar(text))return false;
value=convert_number(text);
return true;
}
bool read_bool(std::string_view text,bool& value) noexcept
{
if(text=="true"){
value=true;
return true;
}
if(text=="false"){
value=false;
return true;
}
return false;
}
bool is_array_type(const asITypeInfo* type) noexcept
{
if(!(type->GetFlags()&asOBJ_TEMPLATE)||std::strcmp(type->GetName(),"array")!=0)return false;
const char* space=type->GetNamespace();
return !space||!*space;
}
// The text format's tag of array<T> by T's type id; false for element types it cannot write.
bool array_tag_of(const DictionaryCache& cache,int element_type_id,ArrayTag& tag) noexcept
{
switch(element_type_id){
case asTYPEID_BOOL:tag=ArrayTag::boolean;return true;
case asTYPEID_INT8:tag=ArrayTag::int8;return true;
case asTYPEID_INT16:tag=ArrayTag::int16;return true;
case asTYPEID_INT32:tag=ArrayTag::int32;return true;
case asTYPEID_INT64:tag=ArrayTag::int64;return true;
case asTYPEID_UINT8:tag=ArrayTag::uint8;return true;
case asTYPEID_UINT16:tag=ArrayTag::uint16;return true;
case asTYPEID_UINT32:tag=ArrayTag::uint32;return true;
case asTYPEID_UINT64:tag=ArrayTag::uint64;return true;
case asTYPEID_FLOAT:tag=ArrayTag::float32;return true;
case asTYPEID_DOUBLE:tag=ArrayTag::float64;return true;
default:break;
}
if(element_type_id==cache.string_type_id)tag=ArrayTag::string;
else if(element_type_id==(cache.dictionary_type_id|asTYPEID_OBJHANDLE))tag=ArrayTag::dictionary_handle;
else if(element_type_id==cache.dictionary_type_id)tag=ArrayTag::dictionary_object;
else return false;
return true;
}
}

asITypeInfo* DictionaryCache::array_type(ArrayTag tag) noexcept
{
std::atomic<asITypeInfo*>& slot=arrays[static_cast<int>(tag)];
if(asITypeInfo* type=slot.load(std::memory_order_acquire))return type;
// Threads racing here find the same type.
asITypeInfo* type=engine->GetTypeInfoByDecl(array_type_declarations[static_cast<int>(tag)]);
if(type)slot.store(type,std::memory_order_release);
return type;
}

// Writes the text format; throws std::runtime_error for values it cannot write.
class DictionaryWriter {
public:
explicit DictionaryWriter(const DictionaryCache& cache) noexcept:cache_(cache) {}
std::string write(const Dictionary& dictionary)
{
out_.append(header).push_back('\n');
open_.push_back(&dictionary);
entries(dictionary,0);
return std::move(out_);
}
private:
[[noreturn]] void fail(std::string_view key,std::string_view reason)
{
throw std::runtime_error("cannot serialize "+shown_key(key)+": "+std::string(reason));
}
[[noreturn]] void unsupported(std::string_view key,int type_id)
{
fail(key,"unsupported type "+declaration_of(cache_.engine,type_id));
}
void entries(const Dictionary& dictionary,int depth)
{
for(std::uint32_t index=dictionary.first_;index!=no_entry;index=dictionary.entry(index).next){
const Dictionary::Entry& item=dictionary.entry(index);
value(item.key,item.value,depth);
}
}
// The count line and entries of a nested dictionary (or "null"), at depth.
void nested(std::string_view key,const Dictionary* dictionary,int depth)
{
if(!dictionary){
out_.append("null\n");
return;
}
if(depth>Dictionary::max_depth)fail(key,"nested too deeply");
for(const Dictionary* open:open_){
if(open==dictionary)fail(key,"the dictionary contains itself");
}
append_integer(out_,dictionary->live_);
out_.push_back('\n');
open_.push_back(dictionary);
entries(*dictionary,depth);
open_.pop_back();
}
void value(std::string_view key,const DictionaryValue& item,int depth)
{
const int type_id=item.type_id();
switch(type_id){
case 0:
out_.append("none ");
append_quoted(out_,key);
out_.push_back('\n');
return;
case asTYPEID_INT64:
line_start("int64",key);
append_integer(out_,item.integer());
out_.push_back('\n');
return;
case asTYPEID_DOUBLE:
line_start("double",key);
append_floating(out_,item.number());
out_.push_back('\n');
return;
case asTYPEID_BOOL:
line_start("bool",key);
out_.append(item.boolean()?"true\n":"false\n");
return;
default:
break;
}
asITypeInfo* type=item.object_type();
if(type==cache_.string_type){
line_start("string",key);
append_quoted(out_,*static_cast<const std::string*>(item.object()));
out_.push_back('\n');
return;
}
if(type==cache_.dictionary_type){
line_start("dictionary",key);
nested(key,static_cast<const Dictionary*>(item.object()),depth+1);
return;
}
if(type&&is_array_type(type)){
array(key,type_id,static_cast<const CScriptArray*>(item.object()),depth+1);
return;
}
unsupported(key,type_id);
}
void line_start(std::string_view tag,std::string_view key)
{
out_.append(tag).push_back(' ');
append_quoted(out_,key);
out_.push_back(' ');
}
bool tag_of(int element_type_id,ArrayTag& tag) const noexcept
{
return array_tag_of(cache_,element_type_id,tag);
}
void array(std::string_view key,int type_id,const CScriptArray* items,int depth)
{
asITypeInfo* type=cache_.engine->GetTypeInfoById(type_id);
const int element_type_id=type->GetSubTypeId();
ArrayTag tag;
if(!tag_of(element_type_id,tag))unsupported(key,type_id);
if(depth>Dictionary::max_depth)fail(key,"nested too deeply");
line_start(array_tag_names[static_cast<int>(tag)],key);
if(!items){
out_.append("null\n");
return;
}
const asUINT count=items->GetSize();
append_unsigned(out_,count);
out_.push_back('\n');
for(asUINT at=0;at<count;++at){
const void* element=items->At(at);
switch(tag){
case ArrayTag::boolean:out_.append(*static_cast<const bool*>(element)?"true":"false");break;
case ArrayTag::int8:append_integer(out_,*static_cast<const std::int8_t*>(element));break;
case ArrayTag::int16:append_integer(out_,*static_cast<const std::int16_t*>(element));break;
case ArrayTag::int32:append_integer(out_,*static_cast<const std::int32_t*>(element));break;
case ArrayTag::int64:append_integer(out_,*static_cast<const std::int64_t*>(element));break;
case ArrayTag::uint8:append_unsigned(out_,*static_cast<const std::uint8_t*>(element));break;
case ArrayTag::uint16:append_unsigned(out_,*static_cast<const std::uint16_t*>(element));break;
case ArrayTag::uint32:append_unsigned(out_,*static_cast<const std::uint32_t*>(element));break;
case ArrayTag::uint64:append_unsigned(out_,*static_cast<const std::uint64_t*>(element));break;
case ArrayTag::float32:append_floating(out_,*static_cast<const float*>(element));break;
case ArrayTag::float64:append_floating(out_,*static_cast<const double*>(element));break;
case ArrayTag::string:append_quoted(out_,*static_cast<const std::string*>(element));break;
case ArrayTag::dictionary_handle:nested(key,static_cast<const Dictionary*>(load_pointer(element)),depth+1);continue;
case ArrayTag::dictionary_object:nested(key,static_cast<const Dictionary*>(element),depth+1);continue;
case ArrayTag::count:break;
}
out_.push_back('\n');
}
}

const DictionaryCache& cache_;
std::string out_;
// The dictionaries being written, outermost first.
std::vector<const Dictionary*> open_;
};

// Reads the text format into a private dictionary; false at the first malformed line.
class DictionaryReader {
public:
DictionaryReader(std::string_view text,DictionaryCache& cache) noexcept:text_(text),cache_(cache) {}
bool read(Dictionary& target)
{
std::string_view line;
if(!next_line(line)||line!=header)return false;
while(next_line(line)){
if(!entry(line,target,0))return false;
}
return true;
}
private:
bool next_line(std::string_view& line) noexcept
{
if(position_>=text_.size())return false;
const std::size_t end=text_.find('\n',position_);
const std::size_t stop=end==std::string_view::npos?text_.size():end;
line=text_.substr(position_,stop-position_);
if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
position_=end==std::string_view::npos?text_.size():end+1;
return true;
}
// A count no larger than the lines the rest of the text can hold (each at least one byte and a line end).
bool read_count(std::string_view text,std::uint32_t& count) const noexcept
{
if(!read_whole_integer(text,count)||count>static_cast<std::uint32_t>(INT_MAX))return false;
return count<=(text_.size()-position_+1)/2;
}
bool entry(std::string_view line,Dictionary& target,int depth)
{
const std::size_t space=line.find(' ');
if(space==std::string_view::npos)return false;
const std::string_view tag=line.substr(0,space);
std::string_view rest=line.substr(space+1);
std::string key;
if(!read_quoted(rest,key))return false;
const std::uint64_t hash=table_hash(key);
if(target.find_position(key,hash)!=no_entry)return false;
DictionaryValue item;
if(tag=="none"){
if(!rest.empty())return false;
}else{
if(rest.size()<2||rest[0]!=' ')return false;
if(!payload(tag,rest.substr(1),item,depth))return false;
}
target.reserve(1);
target.insert_new(std::move(key),hash,item);
return true;
}
bool payload(std::string_view tag,std::string_view text,DictionaryValue& item,int depth)
{
if(tag=="int64"){
std::int64_t value;
if(!read_whole_integer(text,value))return false;
item.set_integer(value);
return true;
}
if(tag=="double"){
double value;
if(!read_double(text,value))return false;
item.set_number(value);
return true;
}
if(tag=="bool"){
bool value;
if(!read_bool(text,value))return false;
item.set_boolean(value);
return true;
}
if(tag=="string"){
std::string value;
if(!read_quoted(text,value)||!text.empty())return false;
item.adopt(new_string(std::move(value)),cache_.string_type,cache_.string_type_id);
return true;
}
if(tag=="dictionary"){
if(text=="null"){
item.adopt(nullptr,cache_.dictionary_type,cache_.dictionary_type_id|asTYPEID_OBJHANDLE);
return true;
}
Dictionary* nested=nullptr;
if(!nested_dictionary(text,nested,depth+1))return false;
item.adopt(nested,cache_.dictionary_type,cache_.dictionary_type_id|asTYPEID_OBJHANDLE);
return fill(*nested,depth+1);
}
for(int at=0;at<static_cast<int>(ArrayTag::count);++at){
if(tag==array_tag_names[at])return array(static_cast<ArrayTag>(at),text,item,depth+1);
}
return false;
}
// Reads a nested dictionary's count and creates it; fill() then reads its entries. The caller owns the reference.
bool nested_dictionary(std::string_view text,Dictionary*& nested,int depth)
{
if(depth>Dictionary::max_depth||!read_count(text,pending_))return false;
nested=Dictionary::create(cache_);
return true;
}
bool fill(Dictionary& nested,int depth)
{
const std::uint32_t count=pending_;
for(std::uint32_t at=0;at<count;++at){
std::string_view line;
if(!next_line(line)||!entry(line,nested,depth))return false;
}
return true;
}
bool array(ArrayTag tag,std::string_view text,DictionaryValue& item,int depth)
{
if(depth>Dictionary::max_depth)return false;
asITypeInfo* type=cache_.array_type(tag);
if(!type)return false;
const int handle_id=type->GetTypeId()|asTYPEID_OBJHANDLE;
if(text=="null"){
item.adopt(nullptr,type,handle_id);
return true;
}
std::uint32_t count;
if(!read_count(text,count))return false;
CScriptArray* items=CScriptArray::Create(type,count);
if(!items)return false;
item.adopt(items,type,handle_id);
for(std::uint32_t at=0;at<count;++at){
std::string_view line;
if(!next_line(line)||!element(tag,line,*items,at,depth))return false;
}
return true;
}
template<class T>
static bool read_ranged(std::string_view text,void* slot) noexcept
{
std::int64_t value;
if(!read_whole_integer(text,value)||value<static_cast<std::int64_t>(std::numeric_limits<T>::min())||value>static_cast<std::int64_t>(std::numeric_limits<T>::max()))return false;
const T narrow=static_cast<T>(value);
std::memcpy(slot,&narrow,sizeof narrow);
return true;
}
bool element(ArrayTag tag,std::string_view text,CScriptArray& items,std::uint32_t at,int depth)
{
void* slot=items.At(at);
switch(tag){
case ArrayTag::boolean:{
bool value;
if(!read_bool(text,value))return false;
*static_cast<bool*>(slot)=value;
return true;
}
case ArrayTag::int8:return read_ranged<std::int8_t>(text,slot);
case ArrayTag::int16:return read_ranged<std::int16_t>(text,slot);
case ArrayTag::int32:return read_ranged<std::int32_t>(text,slot);
case ArrayTag::int64:return read_whole_integer(text,*static_cast<std::int64_t*>(slot));
case ArrayTag::uint8:return read_ranged<std::uint8_t>(text,slot);
case ArrayTag::uint16:return read_ranged<std::uint16_t>(text,slot);
case ArrayTag::uint32:return read_ranged<std::uint32_t>(text,slot);
case ArrayTag::uint64:return read_whole_integer(text,*static_cast<std::uint64_t*>(slot));
case ArrayTag::float32:{
double value;
// Refuse only what would round to infinity (the shortest text of FLT_MAX reads as a double just above it); the cast of anything below is
// defined and rounds to the nearest float.
if(!read_double(text,value)||(std::isfinite(value)&&std::fabs(value)>=0x1.ffffffp127))return false;
*static_cast<float*>(slot)=static_cast<float>(value);
return true;
}
case ArrayTag::float64:return read_double(text,*static_cast<double*>(slot));
case ArrayTag::string:{
std::string value;
if(!read_quoted(text,value)||!text.empty())return false;
*static_cast<std::string*>(slot)=std::move(value);
return true;
}
case ArrayTag::dictionary_handle:{
if(text=="null")return true;
Dictionary* nested=nullptr;
if(!nested_dictionary(text,nested,depth+1))return false;
// The array's handle slot takes over the reference.
store_pointer(slot,nested);
return fill(*nested,depth+1);
}
case ArrayTag::dictionary_object:{
std::uint32_t count;
if(depth+1>Dictionary::max_depth||!read_count(text,count))return false;
pending_=count;
return fill(*static_cast<Dictionary*>(slot),depth+1);
}
case ArrayTag::count:break;
}
return false;
}

std::string_view text_;
std::size_t position_=0;
DictionaryCache& cache_;
// The entry count nested_dictionary() read, for the following fill().
std::uint32_t pending_=0;
};

std::string Dictionary::serialize() const
{
return DictionaryWriter(*cache_).write(*this);
}

bool Dictionary::deserialize(std::string_view text)
{
Dictionary parsed(*cache_);
if(!DictionaryReader(text,*cache_).read(parsed))return false;
commit(parsed);
return true;
}

// ---- Dictionary: neighbours, rename, types, sorting and clone ----

namespace {
// An open-addressing map from object addresses to numbers below no_entry (linear probing, power-of-two size, at most half full); it allocates
// on its first insert only.
class PointerMap {
public:
// The number stored for key, or no_entry.
std::uint32_t find(const void* key) const noexcept
{
if(slots_.empty())return no_entry;
for(std::size_t at=spread(key)&mask_;;at=(at+1)&mask_){
const Slot& slot=slots_[at];
if(slot.key==key)return slot.value;
if(!slot.key)return no_entry;
}
}
// Stores value for key, which must be missing.
void insert(const void* key,std::uint32_t value)
{
if((count_+1)*2>slots_.size())grow();
place(key,value);
++count_;
}
// True when key was missing and is now present.
bool add(const void* key)
{
if(find(key)!=no_entry)return false;
insert(key,0);
return true;
}
private:
struct Slot {
const void* key;
std::uint32_t value;
};
static std::size_t spread(const void* key) noexcept
{
// splitmix64's finalizer: addresses differ mostly in their middle bits.
std::uint64_t value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key));
value=(value^(value>>30))*0xBF58476D1CE4E5B9u;
value=(value^(value>>27))*0x94D049BB133111EBu;
return static_cast<std::size_t>(value^(value>>31));
}
void place(const void* key,std::uint32_t value) noexcept
{
std::size_t at=spread(key)&mask_;
while(slots_[at].key)at=(at+1)&mask_;
slots_[at]=Slot{key,value};
}
void grow()
{
std::vector<Slot> old(slots_.empty()?16:slots_.size()*2,Slot{nullptr,0});
old.swap(slots_);
mask_=slots_.size()-1;
for(const Slot& slot:old){
if(slot.key)place(slot.key,slot.value);
}
}
std::vector<Slot> slots_;
std::size_t mask_=0;
std::size_t count_=0;
};
// Calls a script function on the active context (its state pushed) or on a context of the engine's pool, and gives it back.
class NestedCall {
public:
explicit NestedCall(asIScriptEngine* engine)
{
context_=asGetActiveContext();
if(context_){
if(context_->GetEngine()==engine&&context_->PushState()>=0)nested_=true;
else context_=nullptr;
}
if(!context_){
engine_=engine;
context_=engine->RequestContext();
if(!context_)throw std::runtime_error("no script context for the comparison");
}
}
~NestedCall()
{
if(nested_){
const asEContextState state=context_->GetState();
context_->PopState();
if(state==asEXECUTION_ABORTED)context_->Abort();
}else{
engine_->ReturnContext(context_);
}
}
NestedCall(const NestedCall&)=delete;
NestedCall& operator=(const NestedCall&)=delete;
asIScriptContext* context() const noexcept {return context_;}
private:
asIScriptContext* context_=nullptr;
asIScriptEngine* engine_=nullptr;
bool nested_=false;
};
// A comparison that did not finish: the state Execute() returned.
struct ComparisonStopped {
int state;
};
// Holds one reference to a dictionary for a scope.
class DictionaryHold {
public:
explicit DictionaryHold(const Dictionary& dictionary) noexcept:dictionary_(dictionary) {dictionary_.add_ref();}
~DictionaryHold() {dictionary_.release();}
DictionaryHold(const DictionaryHold&)=delete;
DictionaryHold& operator=(const DictionaryHold&)=delete;
private:
const Dictionary& dictionary_;
};
}

bool Dictionary::key_after(const std::string& key,std::string& next) const
{
const std::uint32_t found=find_position(key,table_hash(key));
if(found==no_entry)return false;
const std::uint32_t at=entry(index_[found].entry-1).next;
if(at==no_entry)return false;
next=entry(at).key;
return true;
}

bool Dictionary::key_before(const std::string& key,std::string& previous) const
{
const std::uint32_t found=find_position(key,table_hash(key));
if(found==no_entry)return false;
const std::uint32_t at=entry(index_[found].entry-1).prev;
if(at==no_entry)return false;
previous=entry(at).key;
return true;
}

bool Dictionary::rename(const std::string& key,const std::string& new_key)
{
const std::uint32_t found=find_position(key,table_hash(key));
if(found==no_entry)return false;
if(same_text(key,new_key))return true;
const std::uint64_t hash=table_hash(new_key);
if(find_position(new_key,hash)!=no_entry)return false;
const std::uint32_t index=index_[found].entry-1;
// The name is stored first, so a failed copy (std::bad_alloc) changes nothing; moving slots below compares stored hashes only. The key count
// stays the same, so the index stays at most half full.
entry(index).key.assign(new_key);
erase_position(found);
std::uint32_t position=home(hash);
while(index_[position].entry)position=(position+1)&mask_;
index_[position]=Slot{hash,index+1,0};
return true;
}

int Dictionary::type_of(const std::string& key) const noexcept
{
const DictionaryValue* value=find(key);
if(!value)return kind_missing;
switch(value->type_id()){
case 0:return kind_none;
case asTYPEID_BOOL:return kind_bool;
case asTYPEID_INT64:return kind_int64;
case asTYPEID_DOUBLE:return kind_double;
default:break;
}
const asITypeInfo* type=value->object_type();
if(type==cache_->string_type)return kind_string;
if(type==cache_->dictionary_type)return kind_dictionary;
return is_array_type(type)?kind_array:kind_object;
}

template<class IndexAt>
void Dictionary::relink(IndexAt index_at,std::uint32_t count) noexcept
{
if(count==0)return;
std::uint32_t previous=no_entry;
Entry* previous_item=nullptr;
for(std::uint32_t at=0;at<count;++at){
const std::uint32_t index=index_at(at);
Entry& item=entry(index);
item.prev=previous;
if(previous_item)previous_item->next=index;
else first_=index;
previous=index;
previous_item=&item;
}
previous_item->next=no_entry;
last_=previous;
}

void Dictionary::sort_own_keys()
{
if(live_<2)return;
struct Keyed {
const std::string* key;
std::uint32_t index;
};
std::vector<Keyed> keyed;
keyed.reserve(live_);
bool sorted=true;
const std::string* last=nullptr;
for(std::uint32_t index=first_;index!=no_entry;index=entry(index).next){
const std::string& key=entry(index).key;
if(sorted&&last&&!(*last<key))sorted=false;
keyed.push_back(Keyed{&key,index});
last=&key;
}
// Already in order (a dictionary kept sorted): nothing to relink.
if(sorted)return;
// Keys are unique, so the order is total and std::sort's instability cannot show.
std::sort(keyed.begin(),keyed.end(),[](const Keyed& a,const Keyed& b){return *a.key<*b.key;});
relink([&keyed](std::uint32_t at){return keyed[at].index;},live_);
}

void Dictionary::sort_keys(bool nested)
{
sort_own_keys();
if(!nested)return;
// Every dictionary reachable through the values, each once (this one is marked first, so a cycle back to it ends). Sorting runs no script
// code, so nothing can change while the walk goes on.
PointerMap seen;
seen.add(this);
std::vector<Dictionary*> pending;
const DictionaryCache& cache=*cache_;
auto reach=[&](const Dictionary& from){
for(std::uint32_t index=from.first_;index!=no_entry;index=from.entry(index).next){
const DictionaryValue& value=from.entry(index).value;
void* object=value.object();
if(!object)continue;
asITypeInfo* type=value.object_type();
if(type==cache.dictionary_type){
if(seen.add(object))pending.push_back(static_cast<Dictionary*>(object));
continue;
}
ArrayTag tag;
if(!is_array_type(type)||!array_tag_of(cache,type->GetSubTypeId(),tag))continue;
if(tag!=ArrayTag::dictionary_handle&&tag!=ArrayTag::dictionary_object)continue;
const auto* items=static_cast<const CScriptArray*>(object);
const asUINT count=items->GetSize();
for(asUINT at=0;at<count;++at){
void* element=tag==ArrayTag::dictionary_handle?load_pointer(items->At(at)):const_cast<void*>(items->At(at));
if(element&&seen.add(element))pending.push_back(static_cast<Dictionary*>(element));
}
}
};
reach(*this);
while(!pending.empty()){
Dictionary* next=pending.back();
pending.pop_back();
next->sort_own_keys();
reach(*next);
}
}

void Dictionary::sort(asIScriptFunction* less)
{
if(!less)throw std::invalid_argument("the comparison is null");
if(live_<2)return;
// The comparison may drop the last other reference to this dictionary.
DictionaryHold hold(*this);
// Both buffers exist before any script code runs; the merges only move indices between them.
const std::size_t count=live_;
std::vector<std::uint32_t> order;
order.reserve(count);
for(std::uint32_t index=first_;index!=no_entry;index=entry(index).next)order.push_back(index);
std::vector<std::uint32_t> scratch(count);
int stopped=asEXECUTION_FINISHED;
std::string exception;
{
NestedCall call(cache_->engine);
asIScriptContext* context=call.context();
// Entries never move, so the keys and values handed out stay valid memory even when the comparison changes the dictionary. Prepare() with
// the function the context ran last reuses its setup, so each call only sets the arguments again.
auto less_than=[this,context,less](std::uint32_t a,std::uint32_t b){
Entry& first=entry(a);
Entry& second=entry(b);
context->Prepare(less);
context->SetArgAddress(0,&first.key);
context->SetArgAddress(1,&first.value);
context->SetArgAddress(2,&second.key);
context->SetArgAddress(3,&second.value);
const int state=context->Execute();
if(state!=asEXECUTION_FINISHED)throw ComparisonStopped{state};
return context->GetReturnByte()!=0;
};
try{
// Bottom-up merge sort: every loop is bounded by indices, never by what less answers, so any answer keeps every access in range and the
// buffer a permutation of the entries. Stable: the right run's element goes first only when it is less than the left run's.
std::uint32_t* from=order.data();
std::uint32_t* to=scratch.data();
for(std::size_t width=1;width<count;width*=2){
for(std::size_t low=0;low<count;low+=2*width){
const std::size_t middle=std::min(low+width,count);
const std::size_t high=std::min(low+2*width,count);
std::size_t left=low;
std::size_t right=middle;
std::size_t out=low;
while(left<middle&&right<high){
if(less_than(from[right],from[left]))to[out++]=from[right++];
else to[out++]=from[left++];
}
while(left<middle)to[out++]=from[left++];
while(right<high)to[out++]=from[right++];
}
std::swap(from,to);
}
if(from!=order.data())std::copy(from,from+count,order.data());
}
catch(const ComparisonStopped& failure){
stopped=failure.state;
if(stopped==asEXECUTION_EXCEPTION){
if(const char* text=context->GetExceptionString())exception=text;
}
}
}
if(stopped==asEXECUTION_EXCEPTION)throw std::runtime_error(exception);
// An abort is passed on by NestedCall; nothing else is said.
if(stopped==asEXECUTION_ABORTED)return;
if(stopped!=asEXECUTION_FINISHED)throw std::runtime_error("the comparison did not finish");
// The order is relinked only when it still holds exactly the live entries (distinct indices, each live, as many as there are).
if(order.size()!=live_)throw std::runtime_error("the dictionary changed during sort");
for(const std::uint32_t index:order){
const std::uint32_t prev=entry(index).prev;
if(prev==free_mark||prev==pending_mark)throw std::runtime_error("the dictionary changed during sort");
}
relink([&order](std::uint32_t at){return order[at];},live_);
}

void Dictionary::put_sorted(const std::string& key,DictionaryValue& value)
{
const std::uint64_t hash=table_hash(key);
const std::uint32_t position=find_position(key,hash);
if(position!=no_entry){
entry(index_[position].entry-1).value.swap(value);
return;
}
reserve(1);
// The first key that sorts after the new one, found before the insert (so the walk never meets it).
std::uint32_t at=first_;
while(at!=no_entry&&!(key<entry(at).key))at=entry(at).next;
const std::uint32_t index=insert_copy(key,hash,value);
if(at!=no_entry){
unlink(index);
link_before(index,at);
}
}

bool Dictionary::set_sorted(const std::string& key,const void* ref,int type_id)
{
DictionaryValue fresh;
if(!fresh.make(ref,type_id,*cache_))return false;
put_sorted(key,fresh);
return true;
}

void Dictionary::set_sorted(const std::string& key,std::int64_t value)
{
DictionaryValue fresh;
fresh.set_integer(value);
put_sorted(key,fresh);
}

void Dictionary::set_sorted(const std::string& key,double value)
{
DictionaryValue fresh;
fresh.set_number(value);
put_sorted(key,fresh);
}

// clone(): phase one reads everything reachable from the source into private copies without running script code or telling the garbage
// collector of anything; phase two hands the new dictionaries to the collector, builds the arrays of dictionaries and links the copies
// together; phase three copies the script objects held by value. Script code can only run in phases two and three, where it reaches no
// dictionary, array or primitive the clone still reads; the by-value objects phase three copies are only referenced until then, so a script
// destructor run by the collector in phase two can still change them (as with opAssign).
class DictionaryCloner {
public:
explicit DictionaryCloner(DictionaryCache& cache) noexcept:cache_(cache) {}
~DictionaryCloner()
{
for(const Node& node:nodes_){
if(node.target)node.target->release();
}
for(const ArrayCopy& copy:arrays_){
if(copy.target)copy.target->Release();
}
}
DictionaryCloner(const DictionaryCloner&)=delete;
DictionaryCloner& operator=(const DictionaryCloner&)=delete;
// The clone with one reference for the caller; nullptr after a copy raised a script exception.
Dictionary* clone(const Dictionary& source)
{
node_of(&source);
for(std::uint32_t at=0;at<nodes_.size();++at){
if(!read(at))return nullptr;
}
for(const Node& node:nodes_)cache_.engine->NotifyGarbageCollectorOfNewObject(node.target,cache_.dictionary_type);
for(ArrayCopy& copy:arrays_){
if(!copy.target)build(copy);
}
for(const Link& link:links_){
void* object;
if(link.is_array){
CScriptArray* items=arrays_[link.target].target;
items->AddRef();
object=items;
}else{
Dictionary* dictionary=nodes_[link.target].target;
dictionary->add_ref();
object=dictionary;
}
link.value->adopt(object,link.type,link.type_id);
}
for(DictionaryValue* value:copies_){
DictionaryValue fresh;
if(!fresh.make_object_copy(value->payload_.object,value->type_,value->type_id_,cache_))return nullptr;
value->swap(fresh);
}
Dictionary* result=nodes_[0].target;
result->add_ref();
return result;
}
private:
struct Node {
const Dictionary* source;
Dictionary* target;
};
// A copied array: flat ones (numbers, strings) are made in phase one; arrays of dictionaries keep their elements' node numbers (no_entry
// for null) until phase two makes them.
struct ArrayCopy {
const CScriptArray* source;
asITypeInfo* type;
CScriptArray* target;
std::vector<std::uint32_t> elements;
};
// A value that phase two points at a copied dictionary (a node) or array.
struct Link {
DictionaryValue* value;
asITypeInfo* type;
int type_id;
std::uint32_t target;
bool is_array;
};
std::uint32_t node_of(const Dictionary* source)
{
const std::uint32_t found=node_memo_.find(source);
if(found!=no_entry)return found;
const auto at=static_cast<std::uint32_t>(nodes_.size());
nodes_.push_back(Node{source,nullptr});
nodes_.back().target=new Dictionary(cache_);
node_memo_.insert(source,at);
return at;
}
std::uint32_t array_of(const CScriptArray* source,asITypeInfo* type,ArrayTag tag)
{
const std::uint32_t found=array_memo_.find(source);
if(found!=no_entry)return found;
const auto at=static_cast<std::uint32_t>(arrays_.size());
arrays_.push_back(ArrayCopy{source,type,nullptr,{}});
array_memo_.insert(source,at);
const asUINT count=source->GetSize();
if(tag==ArrayTag::dictionary_handle||tag==ArrayTag::dictionary_object){
std::vector<std::uint32_t> elements;
elements.reserve(count);
for(asUINT item=0;item<count;++item){
const void* element=tag==ArrayTag::dictionary_handle?load_pointer(source->At(item)):source->At(item);
elements.push_back(element?node_of(static_cast<const Dictionary*>(element)):no_entry);
}
arrays_[at].elements=std::move(elements);
return at;
}
CScriptArray* copy=sized_array(type,count);
arrays_[at].target=copy;
if(tag==ArrayTag::string){
for(asUINT item=0;item<count;++item)*static_cast<std::string*>(copy->At(item))=*static_cast<const std::string*>(source->At(item));
}else if(count){
// Primitives lie in one block (GetBuffer()); the add-on made no objects to replace.
std::memcpy(copy->GetBuffer(),source->At(0),std::size_t{count}*static_cast<std::size_t>(copy->GetElementSize()));
}
return at;
}
// Phase one for node at: its entries in order, each value copied, held for phase three, or left empty for a link.
bool read(std::uint32_t at)
{
const Dictionary& source=*nodes_[at].source;
Dictionary& target=*nodes_[at].target;
target.reserve(source.live_);
for(std::uint32_t index=source.first_;index!=no_entry;index=source.entry(index).next){
const Dictionary::Entry& item=source.entry(index);
const DictionaryValue& value=item.value;
Link link{nullptr,value.type_,value.type_id_,no_entry,false};
if(void* object=value.object()){
if(value.type_==cache_.dictionary_type){
link.target=node_of(static_cast<const Dictionary*>(object));
}else if(is_array_type(value.type_)){
ArrayTag tag;
if(array_tag_of(cache_,value.type_->GetSubTypeId(),tag)){
link.target=array_of(static_cast<const CScriptArray*>(object),value.type_,tag);
link.is_array=true;
}
}
}
DictionaryValue copy;
if(link.target==no_entry&&!copy.snapshot(value,cache_))return false;
const std::uint32_t slot=target.insert_copy(item.key,table_hash(item.key),copy);
DictionaryValue& stored=target.entry(slot).value;
if(link.target!=no_entry){
link.value=&stored;
links_.push_back(link);
}else if(stored.counted_object()){
copies_.push_back(&stored);
}
}
return true;
}
void build(ArrayCopy& copy)
{
const auto count=static_cast<asUINT>(copy.elements.size());
CScriptArray* items=sized_array(copy.type,count);
copy.target=items;
const bool handles=(items->GetElementTypeId()&asTYPEID_OBJHANDLE)!=0;
for(asUINT item=0;item<count;++item){
const std::uint32_t element=copy.elements[item];
// A null handle stays as Create() made it.
if(element==no_entry)continue;
if(handles){
// SetValue() counts its own reference.
Dictionary* dictionary=nodes_[element].target;
items->SetValue(item,&dictionary);
continue;
}
// array<zodiac_dictionary>: the element the add-on made is swapped for the clone, so shared structure keeps its shape. Elements of
// object type are held by pointer (GetBuffer()'s slots); the made one is released (the garbage collector holds it until it collects it).
void** slots=static_cast<void**>(items->GetBuffer());
Dictionary* dictionary=nodes_[element].target;
dictionary->add_ref();
auto* made=static_cast<Dictionary*>(slots[item]);
slots[item]=dictionary;
if(made)made->release();
}
}

DictionaryCache& cache_;
std::vector<Node> nodes_;
std::vector<ArrayCopy> arrays_;
std::vector<Link> links_;
// Values holding a counted object by reference, to be replaced by their own copy in phase three.
std::vector<DictionaryValue*> copies_;
PointerMap node_memo_;
PointerMap array_memo_;
};

Dictionary* Dictionary::clone() const
{
DictionaryCloner cloner(*cache_);
return cloner.clone(*this);
}

// ---- Script bindings ----

Dictionary* DictionaryCache::make_dictionary() noexcept
{
try{
return Dictionary::create(*this);
}
catch(...){
raise_current_exception();
}
return nullptr;
}

Dictionary* DictionaryCache::make_from_list(void* list) noexcept
{
Dictionary* dictionary=nullptr;
try{
dictionary=Dictionary::create(*this);
// The add-on's layout: a count, then per pair (at a 4-byte boundary) the key, the value's type id and the value, inline for primitives and
// value types, a pointer for reference types and handles.
auto* buffer=static_cast<std::byte*>(list);
asUINT count;
std::memcpy(&count,buffer,sizeof count);
buffer+=sizeof count;
while(count--){
if(const auto misaligned=reinterpret_cast<std::uintptr_t>(buffer)&3)buffer+=4-misaligned;
// The key string lies at the 4-byte boundary the engine's list buffer layout gives it, as the add-on also relies on.
const std::string& key=*reinterpret_cast<const std::string*>(buffer);
buffer+=sizeof(std::string);
int type_id;
std::memcpy(&type_id,buffer,sizeof type_id);
buffer+=sizeof type_id;
const void* ref=buffer;
if(type_id&asTYPEID_MASK_OBJECT){
asITypeInfo* type=engine->GetTypeInfoById(type_id);
const bool by_value=type->GetFlags()&asOBJ_VALUE;
if(!by_value&&!(type_id&asTYPEID_OBJHANDLE))ref=load_pointer(buffer);
buffer+=by_value?type->GetSize():sizeof(void*);
}else if(type_id==asTYPEID_VOID){
buffer+=sizeof(void*);
}else{
buffer+=engine->GetSizeOfPrimitiveType(type_id);
}
if(!dictionary->set(key,ref,type_id)){
dictionary->release();
return nullptr;
}
}
return dictionary;
}
catch(...){
raise_current_exception();
}
if(dictionary)dictionary->release();
return nullptr;
}

DictionaryValue& DictionaryCache::value_assign(const void* ref,int type_id,DictionaryValue* self) noexcept
{
try{
self->assign(ref,type_id,*this);
}
catch(...){
raise_current_exception();
}
return *self;
}

DictionaryValue& DictionaryCache::value_assign_value(const DictionaryValue& other,DictionaryValue* self) noexcept
{
try{
self->assign(other,*this);
}
catch(...){
raise_current_exception();
}
return *self;
}

DictionaryValue& DictionaryCache::value_assign_integer(std::int64_t value,DictionaryValue* self) noexcept
{
self->set_integer(value);
return *self;
}

DictionaryValue& DictionaryCache::value_assign_number(double value,DictionaryValue* self) noexcept
{
self->set_number(value);
return *self;
}

void DictionaryCache::value_read(void* out,int type_id,const DictionaryValue* self) noexcept
{
try{
if(!self->get(out,type_id,*this))write_default(out,type_id,*this);
}
catch(...){
raise_current_exception();
}
}

std::int64_t DictionaryCache::value_integer(const DictionaryValue* self) noexcept
{
std::int64_t value=0;
try{
self->get(&value,asTYPEID_INT64,*this);
}
catch(...){
raise_current_exception();
}
return value;
}

std::string DictionaryCache::value_string(const DictionaryValue* self) noexcept
{
try{
std::string value;
self->get(&value,string_type_id,*this);
return value;
}
catch(...){
raise_current_exception();
}
return std::string();
}

double DictionaryCache::value_number(const DictionaryValue* self) noexcept
{
double value=0;
try{
self->get(&value,asTYPEID_DOUBLE,*this);
}
catch(...){
raise_current_exception();
}
return value;
}

namespace {
void construct_value(DictionaryValue* self) noexcept
{
new(self) DictionaryValue();
}
void destruct_value(DictionaryValue* self) noexcept
{
self->~DictionaryValue();
}
// Method-style entry points (asCALL_CDECL_OBJFIRST), wrapped by guarded<> so no C++ exception reaches the engine.
void set_any(Dictionary& self,const std::string& key,const void* ref,int type_id)
{
self.set(key,ref,type_id);
}
void set_integer(Dictionary& self,const std::string& key,const std::int64_t& value)
{
self.set(key,value);
}
void set_number(Dictionary& self,const std::string& key,const double& value)
{
self.set(key,value);
}
bool get_any(const Dictionary& self,const std::string& key,void* out,int type_id)
{
return self.get(key,out,type_id);
}
bool get_integer(const Dictionary& self,const std::string& key,std::int64_t& out)
{
return self.get(key,&out,asTYPEID_INT64);
}
bool get_number(const Dictionary& self,const std::string& key,double& out)
{
return self.get(key,&out,asTYPEID_DOUBLE);
}
DictionaryValue* value_at(Dictionary& self,const std::string& key)
{
return &self.at(key);
}
const DictionaryValue* value_at_const(const Dictionary& self,const std::string& key)
{
if(const DictionaryValue* value=self.find(key))return value;
throw std::runtime_error("key "+shown_key(key)+" not found");
}
CScriptArray* keys(const Dictionary& self)
{
return self.keys();
}
std::string key_at(const Dictionary& self,int index)
{
const std::string* key=self.key_at(index);
if(!key)throw std::out_of_range("index out of range");
return *key;
}
bool key_after(const Dictionary& self,const std::string& key,std::string& next)
{
return self.key_after(key,next);
}
bool key_before(const Dictionary& self,const std::string& key,std::string& previous)
{
return self.key_before(key,previous);
}
bool rename(Dictionary& self,const std::string& key,const std::string& new_key)
{
return self.rename(key,new_key);
}
void sort_keys(Dictionary& self,bool nested)
{
self.sort_keys(nested);
}
void sort_by(Dictionary& self,asIScriptFunction* less)
{
// A handle passed to an application function is the function's to release.
struct Release {
asIScriptFunction* function;
~Release() {if(function)function->Release();}
} release{less};
self.sort(less);
}
void set_sorted_any(Dictionary& self,const std::string& key,const void* ref,int type_id)
{
self.set_sorted(key,ref,type_id);
}
void set_sorted_integer(Dictionary& self,const std::string& key,const std::int64_t& value)
{
self.set_sorted(key,value);
}
void set_sorted_number(Dictionary& self,const std::string& key,const double& value)
{
self.set_sorted(key,value);
}
Dictionary* clone(const Dictionary& self)
{
return self.clone();
}
std::string serialize(const Dictionary& self)
{
return self.serialize();
}
bool deserialize(Dictionary& self,const std::string& text)
{
return self.deserialize(text);
}
Dictionary& assign(Dictionary& self,const Dictionary& other)
{
self.assign(other);
return self;
}
std::uint64_t stable_hash(const std::string& text) noexcept
{
return keyed_hash(stable_keys,text.data(),text.size());
}
void index_stats_binding(const Dictionary& dictionary,asUINT& size,asUINT& largest,asQWORD& total) noexcept
{
index_stats(dictionary,size,largest,total);
}
DictionaryCache& cache_of(asIScriptGeneric* generic) noexcept
{
return *static_cast<DictionaryCache*>(generic->GetEngine()->GetUserData(dictionary_cache_slot));
}
// Not declared noexcept (they cannot throw): asFUNCTION recognizes the generic convention by the exact asGENFUNC_t type.
void factory(asIScriptGeneric* generic)
{
Dictionary* dictionary=cache_of(generic).make_dictionary();
store_pointer(generic->GetAddressOfReturnLocation(),dictionary);
}
void list_factory(asIScriptGeneric* generic)
{
Dictionary* dictionary=cache_of(generic).make_from_list(generic->GetArgAddress(0));
store_pointer(generic->GetAddressOfReturnLocation(),dictionary);
}
void cleanup_cache(asIScriptEngine* engine)
{
delete static_cast<DictionaryCache*>(engine->GetUserData(dictionary_cache_slot));
}
void check(int result,const char* declaration)
{
if(result>=0)return;
throw std::runtime_error(std::string("cannot register \"")+declaration+"\" (angelscript error "+std::to_string(result)+")");
}
}

// Registers zodiac_dictionary_value and zodiac_dictionary; throws std::runtime_error naming the declaration the engine refuses.
void register_dictionary(asIScriptEngine* engine)
{
check(engine->RegisterObjectType("zodiac_dictionary_value",sizeof(DictionaryValue),asOBJ_VALUE|asOBJ_ASHANDLE|asOBJ_GC|asGetTypeTraits<DictionaryValue>()),"zodiac_dictionary_value");
check(engine->RegisterObjectType("zodiac_dictionary",0,asOBJ_REF|asOBJ_GC),"zodiac_dictionary");
auto* cache=new DictionaryCache();
cache->engine=engine;
engine->SetUserData(cache,dictionary_cache_slot);
engine->SetEngineUserDataCleanupCallback(cleanup_cache,dictionary_cache_slot);
auto value_behaviour=[engine](asEBehaviours kind,const char* declaration,const asSFuncPtr& function,asDWORD convention){
check(engine->RegisterObjectBehaviour("zodiac_dictionary_value",kind,declaration,function,convention),declaration);
};
auto value_method=[engine,cache](const char* declaration,const asSFuncPtr& function){
check(engine->RegisterObjectMethod("zodiac_dictionary_value",declaration,function,asCALL_THISCALL_OBJLAST,cache),declaration);
};
value_behaviour(asBEHAVE_CONSTRUCT,"void f()",asFUNCTION(construct_value),asCALL_CDECL_OBJLAST);
value_behaviour(asBEHAVE_DESTRUCT,"void f()",asFUNCTION(destruct_value),asCALL_CDECL_OBJLAST);
value_behaviour(asBEHAVE_ENUMREFS,"void f(int&in)",asMETHOD(DictionaryValue,enum_references),asCALL_THISCALL);
value_behaviour(asBEHAVE_RELEASEREFS,"void f(int&in)",asMETHOD(DictionaryValue,release_references),asCALL_THISCALL);
value_method("zodiac_dictionary_value &opAssign(const zodiac_dictionary_value &in)",asMETHOD(DictionaryCache,value_assign_value));
value_method("zodiac_dictionary_value &opHndlAssign(const ?&in)",asMETHOD(DictionaryCache,value_assign));
value_method("zodiac_dictionary_value &opHndlAssign(const zodiac_dictionary_value &in)",asMETHOD(DictionaryCache,value_assign_value));
value_method("zodiac_dictionary_value &opAssign(const ?&in)",asMETHOD(DictionaryCache,value_assign));
value_method("zodiac_dictionary_value &opAssign(double)",asMETHOD(DictionaryCache,value_assign_number));
value_method("zodiac_dictionary_value &opAssign(int64)",asMETHOD(DictionaryCache,value_assign_integer));
value_method("void opCast(?&out) const",asMETHOD(DictionaryCache,value_read));
value_method("void opConv(?&out) const",asMETHOD(DictionaryCache,value_read));
value_method("int64 opConv() const",asMETHOD(DictionaryCache,value_integer));
value_method("double opConv() const",asMETHOD(DictionaryCache,value_number));
// NVGT's string has a pretty-printing constructor from any value (string(const ?&in, ...)), which string(d[key]) would otherwise pick.
value_method("string opConv() const",asMETHOD(DictionaryCache,value_string));
check(engine->RegisterEnum("zodiac_dictionary_type"),"zodiac_dictionary_type");
constexpr std::pair<const char*,int> kinds[]={{"zdt_missing",kind_missing},{"zdt_none",kind_none},{"zdt_bool",kind_bool},{"zdt_int64",kind_int64},{"zdt_double",kind_double},{"zdt_string",kind_string},{"zdt_dictionary",kind_dictionary},{"zdt_array",kind_array},{"zdt_object",kind_object}};
for(const auto& [name,value]:kinds)check(engine->RegisterEnumValue("zodiac_dictionary_type",name,value),name);
check(engine->RegisterFuncdef("bool zodiac_dictionary_less(const string &in a_key, const zodiac_dictionary_value &in a, const string &in b_key, const zodiac_dictionary_value &in b)"),"zodiac_dictionary_less");
auto behaviour=[engine](asEBehaviours kind,const char* declaration,const asSFuncPtr& function,asDWORD convention){
check(engine->RegisterObjectBehaviour("zodiac_dictionary",kind,declaration,function,convention),declaration);
};
auto method=[engine](const char* declaration,const asSFuncPtr& function,asDWORD convention){
check(engine->RegisterObjectMethod("zodiac_dictionary",declaration,function,convention),declaration);
};
// The factories use the generic convention: the engine also calls them itself (CreateScriptObject), where it supports neither auxiliary
// objects nor finding the engine otherwise.
behaviour(asBEHAVE_FACTORY,"zodiac_dictionary@ f()",asFUNCTION(factory),asCALL_GENERIC);
behaviour(asBEHAVE_LIST_FACTORY,"zodiac_dictionary@ f(int&in) {repeat {string, ?}}",asFUNCTION(list_factory),asCALL_GENERIC);
behaviour(asBEHAVE_ADDREF,"void f()",asMETHOD(Dictionary,add_ref),asCALL_THISCALL);
behaviour(asBEHAVE_RELEASE,"void f()",asMETHOD(Dictionary,release),asCALL_THISCALL);
behaviour(asBEHAVE_GETREFCOUNT,"int f()",asMETHOD(Dictionary,ref_count),asCALL_THISCALL);
behaviour(asBEHAVE_SETGCFLAG,"void f()",asMETHOD(Dictionary,set_gc_flag),asCALL_THISCALL);
behaviour(asBEHAVE_GETGCFLAG,"bool f()",asMETHOD(Dictionary,gc_flag),asCALL_THISCALL);
behaviour(asBEHAVE_ENUMREFS,"void f(int&in)",asMETHOD(Dictionary,enum_references),asCALL_THISCALL);
behaviour(asBEHAVE_RELEASEREFS,"void f(int&in)",asMETHOD(Dictionary,release_all_references),asCALL_THISCALL);
method("zodiac_dictionary &opAssign(const zodiac_dictionary &in other)",asFUNCTION(guarded<&assign>::call),asCALL_CDECL_OBJFIRST);
method("void set(const string &in key, const ?&in value)",asFUNCTION(guarded<&set_any>::call),asCALL_CDECL_OBJFIRST);
method("void set(const string &in key, const int64 &in value)",asFUNCTION(guarded<&set_integer>::call),asCALL_CDECL_OBJFIRST);
method("void set(const string &in key, const double &in value)",asFUNCTION(guarded<&set_number>::call),asCALL_CDECL_OBJFIRST);
method("bool get(const string &in key, ?&out value) const",asFUNCTION(guarded<&get_any>::call),asCALL_CDECL_OBJFIRST);
method("bool get(const string &in key, int64 &out value) const",asFUNCTION(guarded<&get_integer>::call),asCALL_CDECL_OBJFIRST);
method("bool get(const string &in key, double &out value) const",asFUNCTION(guarded<&get_number>::call),asCALL_CDECL_OBJFIRST);
method("zodiac_dictionary_value &opIndex(const string &in key)",asFUNCTION(guarded<&value_at>::call),asCALL_CDECL_OBJFIRST);
method("const zodiac_dictionary_value &opIndex(const string &in key) const",asFUNCTION(guarded<&value_at_const>::call),asCALL_CDECL_OBJFIRST);
method("bool exists(const string &in key) const",asMETHOD(Dictionary,exists),asCALL_THISCALL);
method("bool remove(const string &in key)",asMETHOD(Dictionary,remove),asCALL_THISCALL);
method("void clear()",asMETHOD(Dictionary,clear),asCALL_THISCALL);
method("int length() const",asMETHOD(Dictionary,length),asCALL_THISCALL);
method("bool empty() const",asMETHOD(Dictionary,empty),asCALL_THISCALL);
method("array<string>@ keys() const",asFUNCTION(guarded<&keys>::call),asCALL_CDECL_OBJFIRST);
method("bool move_by(const string &in key, int delta)",asMETHOD(Dictionary,move_by),asCALL_THISCALL);
method("bool move(const string &in key, int index)",asMETHOD(Dictionary,move),asCALL_THISCALL);
method("int index_of(const string &in key) const",asMETHOD(Dictionary,index_of),asCALL_THISCALL);
method("string key_at(int index) const",asFUNCTION(guarded<&key_at>::call),asCALL_CDECL_OBJFIRST);
method("bool key_after(const string &in key, string &out next) const",asFUNCTION(guarded<&key_after>::call),asCALL_CDECL_OBJFIRST);
method("bool key_before(const string &in key, string &out previous) const",asFUNCTION(guarded<&key_before>::call),asCALL_CDECL_OBJFIRST);
method("bool rename(const string &in key, const string &in new_key)",asFUNCTION(guarded<&rename>::call),asCALL_CDECL_OBJFIRST);
method("zodiac_dictionary_type type_of(const string &in key) const",asMETHOD(Dictionary,type_of),asCALL_THISCALL);
method("void sort_keys(bool nested = false)",asFUNCTION(guarded<&sort_keys>::call),asCALL_CDECL_OBJFIRST);
method("void sort(zodiac_dictionary_less@ less)",asFUNCTION(guarded<&sort_by>::call),asCALL_CDECL_OBJFIRST);
method("void set_sorted(const string &in key, const ?&in value)",asFUNCTION(guarded<&set_sorted_any>::call),asCALL_CDECL_OBJFIRST);
method("void set_sorted(const string &in key, const int64 &in value)",asFUNCTION(guarded<&set_sorted_integer>::call),asCALL_CDECL_OBJFIRST);
method("void set_sorted(const string &in key, const double &in value)",asFUNCTION(guarded<&set_sorted_number>::call),asCALL_CDECL_OBJFIRST);
method("zodiac_dictionary@ clone() const",asFUNCTION(guarded<&clone>::call),asCALL_CDECL_OBJFIRST);
method("string serialize() const",asFUNCTION(guarded<&serialize>::call),asCALL_CDECL_OBJFIRST);
method("bool deserialize(const string &in text)",asFUNCTION(guarded<&deserialize>::call),asCALL_CDECL_OBJFIRST);
cache->dictionary_type=engine->GetTypeInfoByName("zodiac_dictionary");
cache->dictionary_type_id=cache->dictionary_type->GetTypeId();
cache->value_type_id=engine->GetTypeIdByDecl("zodiac_dictionary_value");
cache->string_type=engine->GetTypeInfoByDecl("string");
cache->string_array_type=engine->GetTypeInfoByDecl("array<string>");
if(!cache->string_type||!cache->string_array_type)throw std::runtime_error("zodiac_dictionary needs NVGT's string and array<string> registered first");
cache->string_type_id=cache->string_type->GetTypeId();
// Test hooks.
const char* space=engine->GetDefaultNamespace();
const std::string previous=space?space:"";
check(engine->SetDefaultNamespace("zodiac_dictionary_test"),"namespace zodiac_dictionary_test");
check(engine->RegisterGlobalFunction("uint64 stable_hash(const string &in text)",asFUNCTION(stable_hash),asCALL_CDECL),"uint64 stable_hash(const string &in text)");
check(engine->RegisterGlobalFunction("void index_stats(const zodiac_dictionary &in dictionary, uint &out size, uint &out largest, uint64 &out total)",asFUNCTION(index_stats_binding),asCALL_CDECL),"index_stats");
check(engine->SetDefaultNamespace(previous.c_str()),"namespace");
}
}

plugin_main(nvgt_plugin_shared* shared)
{
if(!prepare_plugin(shared))return false;
#if !defined(NVGT_PLUGIN_STATIC)
// The array add-on compiled into this plugin captured asAllocMem/asFreeMem before prepare_plugin filled them in.
CScriptArray::SetMemoryFunctions(asAllocMem,asFreeMem);
#endif
zodiac_dictionary_plugin::draw_keys();
try{
zodiac_dictionary_plugin::register_dictionary(shared->script_engine);
}
catch(const std::exception& error){
std::fprintf(stderr,"zodiac_dictionary: %s\n",error.what());
return false;
}
return true;
}
