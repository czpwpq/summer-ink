"""Exercise the shipped streaming diffuser with gradients and dark-grey patches.
These numerical checks are not a claim about camera-measured image quality.
"""
from pathlib import Path
import subprocess,sys,tempfile
root=Path(__file__).resolve().parents[1]
c=r'''
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "recipe_palette.h"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"palette check failed %d\n",__LINE__);return 1;}}while(0)
int main(void){
 unsigned seen=0;for(int k=0;k<64;k++){unsigned p=recipe_hilbert[k];CHECK(p<64);for(int j=0;j<k;j++)CHECK(recipe_hilbert[j]!=p);if(k){int a=recipe_hilbert[k-1];CHECK(abs((int)(p&7)-(a&7))+abs((int)(p>>3)-(a>>3))==1);}}
 CHECK(sizeof(RecipeDiffusion)<=104);
 for(int value=32;value<=224;value+=16){
  RecipeDiffusion state={};long long sums[3]={0};unsigned char a[4096],b[4096];
  for(int n=0;n<4096;n++){unsigned id=recipe_diffuse(value,value,value,&state);CHECK(id<16);seen|=1u<<id;a[n]=id;for(int ch=0;ch<3;ch++)sums[ch]+=recipe_decode[recipe_rgb[id][ch]];}
  memset(&state,0,sizeof(state));for(int n=0;n<4096;n++)b[n]=recipe_diffuse(value,value,value,&state);CHECK(!memcmp(a,b,sizeof(a)));
  double mean=(2.0*sums[0]+4.0*sums[1]+sums[2])/(7*4096);CHECK(abs((int)mean-recipe_decode[value])<12);
 }
 CHECK(seen&(1u<<6));CHECK(seen&(1u<<5));
 puts("PASS: Hilbert locality/coverage; <=104-byte state; deterministic replay for four-stage rendering; dark-grey use and bounded mean gradient luminance");
}
'''
with tempfile.TemporaryDirectory(prefix='recipe-palette-',dir=root.parent) as folder:
 folder=Path(folder);(folder/'test.cpp').write_text(c,encoding='utf-8');exe=folder/'test.exe'
 subprocess.run([sys.argv[1],'c++','-std=c++17','-O2','-I'+str(root/'src'),str(folder/'test.cpp'),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
