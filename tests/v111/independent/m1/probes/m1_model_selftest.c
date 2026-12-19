#include "m1_model.h"
#include <stdio.h>
int main(void){static uint8_t b[16384];for(unsigned d=8;d<=240;d+=20){size_t n=m1_model_deep(b,sizeof(b),"m1v deep model","none","none",d);printf("d=%u n=%zu\n",d,n);}return 0;}