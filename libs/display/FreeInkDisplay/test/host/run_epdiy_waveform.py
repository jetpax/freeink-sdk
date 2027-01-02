#!/usr/bin/env python3
"""Check that the quick EPDiy tables clear ink with as many frames as they drew it with and leave
white that stays white alone, and that a DU pass records what it left on the glass."""
from pathlib import Path
import subprocess
import tempfile
src=Path(__file__).resolve().parents[4]/"display/epdiy/src"
high=(src/"highlevel.c").read_text()
a=high.index("static void record_du(")
record=high[a:high.index("\n}\n",a)+3]
stubs={"esp_attr.h":"#define EXT_RAM_BSS_ATTR\n#define IRAM_ATTR\n#define DRAM_ATTR\n",
       "esp_err.h":"typedef int esp_err_t;\n",
       "esp_heap_caps.h":"#include <stdlib.h>\n#define MALLOC_CAP_SPIRAM 0\n#define MALLOC_CAP_8BIT 0\n"
                         "static inline void* heap_caps_malloc(size_t n,int c){(void)c;return malloc(n);}\n"
                         "static inline void heap_caps_free(void* p){free(p);}\n",
       "esp_log.h":"#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n"}
code=r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "waveforms/my_waveform.h"
"""+record+r"""
// White frames less black ones, from one level to another.
static int net(const EpdWaveform* w,int mode,int from,int to) {
  for(int m=0;m<w->num_modes;++m) {
    if(w->mode_data[m]->type!=mode) continue;
    const EpdWaveformPhases* p=w->mode_data[m]->range_data[0];
    int n=0;
    for(int f=0;f<p->phases;++f) {
      const int a=(p->luts[f*64+to*4+from/4]>>((3-from%4)*2))&3;
      n+=(a==2)-(a==1);
    }
    return n;
  }
  assert(0);return 0;
}
int main(void) {
  my_waveform_init();
  const EpdWaveform* du=my_waveform_short_du();
  const EpdWaveform* gc=my_waveform_fast();
  assert(net(du,1,15,15)==0 && net(gc,2,15,15)==0);
  // Black that stays is kept black by one frame: with none it fades, with four it shows once cleared.
  assert(net(du,1,0,0)==-1);
  assert(net(du,1,15,0)==-7 && net(du,1,0,15)==7);
  assert(net(gc,2,15,0)==-11 && net(gc,2,0,15)==11);
  for(int g=1;g<15;++g) assert(abs(net(gc,2,15,g)+net(gc,2,g,15))<=1);
  // Light gray lands as white in a DU pass, dark gray as black: already there, not driven.
  for(int g=8;g<15;++g) assert(net(du,1,15,g)==0 && net(du,1,0,g)==7);
  for(int g=1;g<8;++g) assert(net(du,1,0,g)==0 && net(du,1,15,g)==-7);
  // Unchanged gray stays; changed pixels are recorded as the black or white they became.
  uint32_t back[2]={0xFFFF05B7u,0x12345678u};
  const uint32_t front[2]={0xF8705BB7u,0x12345678u};
  record_du(back,front,2);
  assert(back[0]==0xFF000FB7u && back[1]==0x12345678u);
  puts("EPDiy tables: balanced clearing, white left alone, DU records the glass: passed");
  return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="epdiy-waveform-") as tmp:
    tmp=Path(tmp)
    for name,text in stubs.items(): (tmp/name).write_text(text)
    (tmp/"test.c").write_text(code)
    subprocess.run(["cc","-std=gnu11","-I",str(tmp),"-I",str(src),str(tmp/"test.c"),
                    str(src/"waveforms/my_waveform.c"),str(src/"waveforms/my_waveform_trim.c"),"-o",str(tmp/"test")],check=True)
    subprocess.run([str(tmp/"test")],check=True)
