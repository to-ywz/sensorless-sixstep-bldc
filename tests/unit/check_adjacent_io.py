"""Run the production MCPWM pair writers with a register bank and a DSB probe."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
platform = root / "firmware/platform/lks32mc071"
model = root / "firmware/motor/commutation"
source = (platform / "lks_motor_pwm.c").read_text(encoding="utf8")
# Exclude unrelated SDK peripherals without adding test branches to firmware.
writers = source[source.index("static bool live_permit("):source.index("bool lks_motor_pwm_duty(")]
fixture = r"""
#include <assert.h>
#include <stdio.h>
#include "lks32mc07x_lib.h"
#include "lks_motor_pwm.h"
#include "sixstep_table.h"
#define PRT_UNLOCK 0xDEADu
#define PRT_LOCK 0xCAFEu
#define FAIL1_FLAG (1u<<5)
#define TRIP_FLAGS (3u<<4)
uint32_t MCPWM0_PRT,MCPWM0_TCLK,MCPWM0_IO01,MCPWM0_IO23,MCPWM0_FAIL012,MCPWM0_EIF;
static unsigned stopped, fault, writes, shared, keep, outgoing, incoming;
static bool board_stop_pressed(void) { return stopped!=0; }
static unsigned LksProtection_P0ReadRaw(void) { return 0; }
static void observe(void);
#undef __DSB
#define __DSB() observe()
""" + writers + r"""
static void observe(void)
{
    ++writes;
    assert(MCPWM0_PRT==PRT_LOCK && read_pair(shared)==keep);
    assert((MCPWM0_IO23>>8)==0xa5 && read_pair(outgoing)==IO_PAIR_OFF);
    if (writes==1) {
        assert(read_pair(incoming)==IO_PAIR_OFF);
        if (fault==1) stopped=1;
        if (fault==2) { MCPWM0_EIF=FAIL1_FLAG; MCPWM0_FAIL012=0; }
    }
}
int main(void)
{
    for(unsigned s=0;s<6;s++) for(fault=0;fault<3;fault++) {
        SixstepState a,b;
        unsigned n=(s+1)%6;
        assert(sixstep_get(s,&a) && sixstep_get(n,&b));
        unsigned pair[3]={IO_PAIR_OFF,IO_PAIR_OFF,IO_PAIR_OFF};
        pair[a.pwm_phase]=IO_HIGH_SIDE_PWM;
        pair[a.sink_phase]=IO_LOW_SIDE_ON;
        shared=a.pwm_phase==b.pwm_phase?a.pwm_phase:a.sink_phase;
        keep=pair[shared]; outgoing=b.floating_phase; incoming=a.floating_phase;
        MCPWM0_IO01=pair[0]|(pair[1]<<8); MCPWM0_IO23=0xa500|pair[2];
        MCPWM0_TCLK=MCPWM0_TCLK_BASE_CNT0_EN_BIT;
        MCPWM0_FAIL012=MCPWM0_FAIL012_MOE_BIT;
        writes=stopped=MCPWM0_EIF=0;
        assert(!lks_motor_pwm_adjacent(s,(s+2)%6) && !writes);
        assert(lks_motor_pwm_adjacent(s,n)==(fault==0));
        assert(writes==(fault?1u:2u));
        if (fault) assert(read_pair(incoming)==IO_PAIR_OFF);
        else assert(read_pair(b.pwm_phase)==IO_HIGH_SIDE_PWM && read_pair(b.sink_phase)==IO_LOW_SIDE_ON);
        assert(MCPWM0_FAIL012==(fault==2?0u:MCPWM0_FAIL012_MOE_BIT));
    }
    puts("PASS: 6 adjacent maps x normal/STOP/FAIL between writes, preserved common leg and CH3");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "pairs.c"
    path.write_text(fixture, encoding="utf8")
    exe = path.with_suffix(".exe")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Werror", "-I"+str(platform),
                    "-I"+str(model), "-I"+str(root/"tests/unit/lks560_fakes"),
                    str(path), str(model/"sixstep_table.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
