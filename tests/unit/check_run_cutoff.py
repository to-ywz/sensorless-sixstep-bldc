"""Exercise the production timer readback and one-shot against synthetic registers."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / "firmware/platform/lks32mc071/lks_protection.c").read_text(encoding="utf8")
fixture = r"""
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
static struct {unsigned CFG, TH, CMP0, CNT;} timer;
static struct {unsigned EN, OUT, MX, FN, CF;} clu;
#define UTIMER0 (&timer)
#define CLU (&clu)
#define SYS_Module_TIMER0 1u
#define SYS_Module_CL0 2u
#define TRIP_FLAGS 0x30u
#define CL0_EN0_C0EN_BIT 1u
#define CL0_OUT0_C0OUT_BIT 1u
#define CL0_MX0_C0MXA_MASK 15u
#define CL0_MX0_C0MXA(x) (x)
#define CLU_MXA_CLU0_Timer0ch0ovfl 3u
#define CL0_CF0_C0OEN_BIT 1u
#define CL0_CF0_C0CLKSEL(x) ((x)<<1)
#define TIMER0_CFG_EN_BIT (1u<<31)
#define TIMER0_CFG_CLK_DIV(x) ((x)<<20)
#define TIMER_CLK_DIV128 7u
#define ENABLE 1
#define __DSB()
static unsigned SYS_CLK_FEN=3, MCPWM0_FAIL012=0x630, MCPWM0_EIF;
static bool stuck;
#define TIM_TimerCmd(t,en) do {if (!stuck) (t)->CFG |= TIMER0_CFG_EN_BIT;} while(0)
"""
fixture += src[src.index("static bool cutoff_prepared"):src.index("static bool prepare_cutoff(")]
fixture += src[src.index("static bool start_cutoff("):src.index("/** No mux change")]
fixture += r"""
#define BAD(reg,bit) do {reg ^= bit; assert(!LksProtection_CutoffReady()); reg ^= bit;} while(0)
int main(int argc,char **argv) {
    timer.CFG=7u<<20; timer.TH=65535; timer.CMP0=cutoff_counts=56250;
    clu.EN=1; clu.MX=3; clu.FN=255; clu.CF=3;
    assert(!start_cutoff());
    cutoff_prepared=true;
    assert(LksProtection_CutoffReady());
    BAD(timer.CNT,1); BAD(timer.TH,1); BAD(timer.CMP0,1);
    BAD(timer.CFG,1u<<19); BAD(timer.CFG,1u<<18); BAD(timer.CFG,1u<<20);
    BAD(SYS_CLK_FEN,1); BAD(SYS_CLK_FEN,2); BAD(clu.EN,1); BAD(clu.OUT,1);
    BAD(clu.MX,1); BAD(clu.FN,1); BAD(clu.CF,2);
    BAD(MCPWM0_FAIL012,16); BAD(MCPWM0_FAIL012,32);
    BAD(MCPWM0_EIF,16); BAD(MCPWM0_EIF,32);
    stuck=argc>1;
    assert(start_cutoff()==!stuck);
    assert(!start_cutoff());
    timer.CNT=56249; assert(LksProtection_CutoffReady()==!stuck);
    timer.CNT++; assert(!LksProtection_CutoffReady());
    timer.CFG=7u<<20; timer.CNT=0; assert(!start_cutoff());
    puts(stuck ? "PASS timer enable failure, no retry" : "PASS readback, deadline, no restart");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "cutoff.c"
    path.write_text(fixture, encoding="utf8")
    exe = path.with_suffix(".exe")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    subprocess.run([str(exe), "stuck"], check=True)
