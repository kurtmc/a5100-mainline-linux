// A function of libart.so. Android's R$styleable has thousands of static fields, and ART looks at one after the other, 6800 instructions for each field that a program uses for the first time.
// They are in the order of their numbers in the dex file, mostly without a gap, so the number says where the field is. Else halving finds it in a dozen steps.
// If neither does, ART's own function looks for it as before: it knows the parents and the garbage collector's copies, too.
#include <stdint.h>
#pragma GCC visibility push(hidden)
#define FIND "_ZN3art6mirror5Class15FindStaticFieldENS_6ObjPtrINS0_8DexCacheEEEj"

struct Field { uint32_t owner, flags, number, offset; };
struct Fields { uint32_t count; Field all[]; };
struct Class { uint32_t head[4]; const void* dex; uint32_t other[9]; Fields* statics; };

Field* arts_own(Class* c, const void* dex, uint32_t number) __asm__(FIND);
Field* find(Class* c, const void* dex, uint32_t number) __asm__("calls__" FIND);
Field* find(Class* c, const void* dex, uint32_t number) {
    if (c->dex == dex && c->statics) {
        Field* first = c->statics->all;
        uint32_t n = c->statics->count;
        if (n && number - first->number < n && first[number - first->number].number == number) return first + (number - first->number);
        while (n) {
            uint32_t half = n / 2;
            if (first[half].number == number) return first + half;
            if (first[half].number < number) first += half + 1, n -= half + 1;
            else n = half;
        }
    }
    return arts_own(c, dex, number);
}
