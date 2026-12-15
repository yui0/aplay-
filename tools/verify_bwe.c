/* gcc -O2 -I. tools/verify_bwe.c -lm -o /tmp/verify_bwe && /tmp/verify_bwe
 * Bin-centred 48 kHz tones expose cancellation at the 1024-sample hop.
 * Measure the added band alone in 64-sample windows, excluding the ends. */
#include <assert.h>
#include <stdio.h>
#include "cats-codec/cats_bwe.h"
enum { N = CATS_BWE_N, LEN = 24*N };
static double x[2*LEN], y[2*LEN], z[2*LEN];
static double tone(int k,int t) { return sin(6.283185307179586 * k * t / N); }
int main(void) {
  for(int i=0;i<LEN;i++) {
    x[2*i] = .15*tone(80,i)+.1*tone(480,i)+.01*tone(520,i);
    x[2*i+1] = -.5*x[2*i];
  }
  assert(!cats_bwe_process(48000,2,x,LEN,y));
  double lo=1,hi=0;
  for(int i=N;i<LEN-N;i+=64){
    double e=0;
    for(int j=0;j<64;j++){
      int k=2*(i+j);
      assert(y[k+1]==-.5*y[k]);
      double d=y[k]-x[k]; e+=d*d;
    }
    if(e>hi)hi=e;
    if(e<lo)lo=e;
  }
  printf("band ripple %.3f dB\n",10*log10(hi/lo));
  assert(hi>1e-4);
  cats_bwe *b=cats_bwe_new(48000,2);
  assert(b);
  size_t out=0;
  for(int i=0;i<LEN;i+=311) {
    int n=LEN-i<311?LEN-i:311;
    assert(!cats_bwe_push(b,x+2*i,n));
    size_t count=cats_bwe_ready(b);
    if(count)cats_bwe_pull(b,z+2*out,count);
    out+=count;
  }
  assert(!cats_bwe_flush(b));
  assert(out+cats_bwe_ready(b)==LEN);
  cats_bwe_pull(b,z+2*out,LEN-out);
  cats_bwe_free(b);
  assert(!memcmp(y,z,sizeof y));
  for(int i=0;i<LEN;i++)x[2*i+1]+=.05*tone(770,i);
  assert(!cats_bwe_process(48000,2,x,LEN,y));
  double e=0;
  for(int i=0;i<2*LEN;i++)e+=pow(x[i]-y[i],2);
  printf("full-band pair residual %.9f\n",sqrt(e/(2*LEN)));
  assert(10*log10(hi/lo)<3);
  assert(!memcmp(x,y,sizeof y));
  for(unsigned rate=4000;rate<=8000;rate+=1000) {
    assert(!cats_bwe_process(rate,2,x,LEN,y));
    assert(!memcmp(x,y,sizeof y));
  }
}
