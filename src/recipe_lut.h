#ifndef MOINK_RECIPE_LUT_H
#define MOINK_RECIPE_LUT_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
/* A common white start, P7:2/6/9, P7:9 black compensation, then N7:1/2/3.
   RAM 00 holds; 01/10/11 select H2/H3/H4. No MTP programming. */
static inline uint8_t recipe_wire(uint8_t value) {
    static const uint8_t bits[8]={4,7,6,1,0,3,2,5};
    uint8_t out=255;
    for(int i=0;i<8;i++) out^=((value>>i)&1)<<bits[i];
    return out;
}
static inline bool recipe_lut(uint8_t *out,unsigned stage) {
    if(stage<1||stage>3)return false;
    static const uint8_t head[7]={255,103,245,240,246,255,253};
    static const uint8_t doses[3][3]={{2,6,9},{9,0,0},{1,2,3}};
    memset(out,255,2048);memcpy(out,head,7);
    for(int lane=1;lane<=5;lane++) {
        uint8_t s[11]={1,0,0,12,0,0,1,0,0,0,0};
        if(lane>=2&&lane<5){s[1]=stage<3?64:128;s[3]=doses[stage-1][lane-2];}
        for(int i=0;i<11;i++)out[7+88*lane+i]=recipe_wire(s[i]);
    }
    return true;
}
#endif
