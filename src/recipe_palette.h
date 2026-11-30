#ifndef MOINK_RECIPE_PALETTE_H
#define MOINK_RECIPE_PALETTE_H
#include <stdint.h>
/* Profile 3 (P7 / black compensation / N7), MoInk-5590 relative USB-camera
   measurements 2026-11-16. Not absolute colorimetry. Native NAS keeps its
   separate small-state selector; browser uses tetrahedral blue-noise mapping. */
static const uint8_t recipe_rgb[16][3]={{0,0,0},{255,253,255},{255,189,17},{188,0,0},{213,223,233},{136,141,148},{73,81,87},{143,123,67},{186,188,186},{235,236,238},{151,0,0},{216,58,16},{235,119,68},{137,110,25},{187,155,48},{38,53,53}};
static const uint8_t recipe_history[16][4]={{1,3,1,0},{1,0,0,0},{2,0,0,0},{3,0,0,0},{1,1,0,0},{1,3,1,2},{1,3,1,1},{2,3,0,1},{1,3,1,3},{1,2,0,2},{3,3,0,0},{3,0,0,1},{3,0,0,3},{2,2,0,0},{2,3,0,3},{1,1,1,0}};
static inline unsigned recipe_initial(unsigned i){return recipe_history[i][0];}
static inline unsigned recipe_select(unsigned i,unsigned stage){return recipe_history[i][stage];}
/* Table generated with gamma 1.75, matching the project's standard tone domain. */
static const uint8_t recipe_decode[256]={
0,0,0,0,0,0,0,0,1,1,1,1,1,1,2,2,2,2,2,3,3,3,4,4,4,4,5,5,5,6,6,6,7,7,8,8,8,9,9,10,10,10,11,11,12,12,13,13,14,14,15,15,16,16,17,17,18,19,19,20,20,21,21,22,23,23,24,25,25,26,27,27,28,29,29,30,31,31,32,33,34,34,35,36,37,37,38,39,40,40,41,42,43,44,44,45,46,47,48,49,50,50,51,52,53,54,55,56,57,58,59,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,81,82,83,84,85,86,87,88,89,90,92,93,94,95,96,97,98,100,101,102,103,104,106,107,108,109,110,112,113,114,115,117,118,119,120,122,123,124,125,127,128,129,131,132,133,135,136,137,139,140,141,143,144,145,147,148,150,151,152,154,155,157,158,159,161,162,164,165,167,168,170,171,173,174,176,177,179,180,182,183,185,186,188,189,191,192,194,195,197,199,200,202,203,205,206,208,210,211,213,214,216,218,219,221,223,224,226,228,229,231,233,234,236,238,239,241,243,245,246,248,250,252,253,255
};
static inline int recipe_distance(int r,int g,int b){return 2*r*r+4*g*g+b*b;}
/* Streaming Riemersma diffusion. A 16-sample history follows a local Hilbert
   path through JPEG blocks; no full RGB image or scanline allocation is needed. */
struct RecipeDiffusion { int16_t errors[16][3];unsigned head; };
static const uint8_t recipe_hilbert[64]={
0,8,9,1,2,3,11,10,18,19,27,26,25,17,16,24,
32,33,41,40,48,56,57,49,50,58,59,51,43,42,34,35,
36,37,45,44,52,60,61,53,54,62,63,55,47,46,38,39,
31,23,22,30,29,28,20,21,13,12,4,5,6,14,15,7};
static inline unsigned recipe_diffuse(int r,int g,int b,RecipeDiffusion *state){
    static const uint8_t weights[16]={64,48,36,27,20,15,11,9,6,5,4,3,2,2,2,2};
    int input[3]={r,g,b},target[3],best=0,error=0x7fffffff;
    for(int c=0;c<3;c++){
        int sum=0;for(unsigned k=0;k<16;k++)sum+=state->errors[(state->head+k)&15][c]*weights[k];
        target[c]=recipe_decode[input[c]]+sum/256;
        if(target[c]<0)target[c]=0;
        if(target[c]>255)target[c]=255;
    }
    for(int i=0;i<16;i++){
        int d=recipe_distance(target[0]-recipe_decode[recipe_rgb[i][0]],target[1]-recipe_decode[recipe_rgb[i][1]],target[2]-recipe_decode[recipe_rgb[i][2]]);
        if(d<error){error=d;best=i;}
    }
    state->head=(state->head+15)&15;
    for(int c=0;c<3;c++)state->errors[state->head][c]=target[c]-recipe_decode[recipe_rgb[best][c]];
    return (unsigned)best;
}
#endif
