"""Compare RT-01R register decoding with the reviewed snapshot on synthetic inputs."""
from pathlib import Path
import subprocess
import tempfile
from check_protection_gates import selected_source, function, without_comments

root = Path(__file__).resolve().parents[2]
src = Path("firmware/platform/lks32mc071/lks_protection.c")
old = subprocess.check_output(["git","show","f5c42aba:"+src.as_posix()],cwd=root).decode()
code = """
#include <string.h>
#include <assert.h>
#include "lks_protection.h"
#define SYS_Module_MCPWM0 1u
#define MCPWM0_FAIL012_MOE_BIT 64u
#define UNRESOLVED 15u
static unsigned initialized, SYS_CLK_FEN, raw, calls, reads;
static unsigned regs[8];
uint32_t LksProtection_P0ReadRaw(void){calls++;return raw;}
"""
for i,key in enumerate("FAIL012 EIF CH_DEF CH_MASK TCLK FLT SDCFG AUEN".split()):
    code += f"#define MCPWM0_{key} (reads++,regs[{i}])\n"
for name,text in [("baseline",old),("candidate",(root/src).read_text(encoding="utf8"))]:
    text = selected_source(without_comments(text))
    code += f"#define safe_config_matches(x) safe_{name}(x)\n"
    code += "static unsigned safe_config_matches(const ProtectionSnapshot *s){"+function(text,"safe_config_matches")+"}\n"
    code += f"static void {name}(ProtectionSnapshot *s){{"+function(text,"LksProtection_ReadLocked")+"}\n#undef safe_config_matches\n"
code += "static void status(unsigned *carrier,unsigned *moe){"+function(text,"LksProtection_StatusLocked")+"}\n"
code += """
int main(void){
  for(unsigned i=0;i<4096*32;i++){
    unsigned v=i/4096, a,b;
    initialized=v!=30; SYS_CLK_FEN=v!=31; raw=v%3;
    unsigned input[]={i%4096,v,21^(v==3),63^(v==4),v==5?68:4,v==6,v==7?16:0,v==8};
    memcpy(regs,input,sizeof regs);
    ProtectionSnapshot x,y;
    memset(&x,0x55,sizeof x); memset(&y,0xaa,sizeof y);
    calls=reads=0; baseline(&x); unsigned c=calls,r=reads;
    calls=reads=0; candidate(&y);
    assert(calls==c && reads==r && !memcmp(&x,&y,sizeof x));
    reads=0; status(&a,&b);
    assert(reads==2*x.mcpwm_readable && a==!!(x.tclk&64) && b==x.moe);
  }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/"compare.exe"
    subprocess.run(["gcc","-std=c99","-O2","-I",str(root/src.parent),"-xc","-","-o",str(exe)],input=code.encode(),check=True)
    subprocess.run([exe],check=True)
print("131072 synthetic register combinations PASS")
