"""Execute the formal six-pad handoff against a simulated GPIO register bank."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
platform = root / "firmware/platform/lks32mc071"
board = root / "firmware/board/lks_evb_mvpowpre"
src = (platform / "lks_protection.c").read_text(encoding="utf8")
body = src[src.index("static bool output_ready("):src.index("#endif",src.index("static bool output_ready("))]
off = src[src.index("/* Safe disable"):src.index("ProtectionResult LksProtection_Init(")]
gpio = (board / "board_init.c").read_text(encoding="utf8")
gpio = gpio[gpio.index("void board_pwm_inputs_off("):gpio.index("static void board_init_heartbeat(")]
fixture = r"""
#include <assert.h>
#include <stdio.h>
#include "board_trial.h"
#include "lks_protection.h"
#include "lks_motor_pwm.h"
#define BOARD_PWM_FIRST_PIN 4
#define BOARD_PWM_LAST_PIN 9
#define BOARD_PWM_PIN_MASK 0x3f0
#define BOARD_PWM_LOW_SIDE_PINS 0x2a0
#define AF3_MCPWM 3
#define PRT_UNLOCK 0xdead
#define PRT_LOCK 0xcafe
#define MCPWM0_FAIL012_MOE_BIT 64
#define MCPWM0_IO01_CH0_NS_BIT 4
#define MCPWM0_IO01_CH0_PS_BIT 8
#define MCPWM0_IO01_CH0_NP_BIT 1
#define MCPWM0_IO01_CH0_SCTRLN_BIT 16
typedef struct {unsigned F7654,FBA98,PIE,POE;} Pads;
static Pads pads,*GPIO1=&pads;
#define ADC_TRIG_MCPWM0_T0 1u
static struct { unsigned TRIG; } adc;
#define ADC0 (&adc)
static unsigned MCPWM0_TMR0;
static unsigned MCPWM0_DTH00=48,MCPWM0_DTH01=48,MCPWM0_TH0=1500;
static unsigned MCPWM0_TH00=65386,MCPWM0_TH10=65386,MCPWM0_TH20=65386;
static unsigned MCPWM0_TH01=150,MCPWM0_TH11=150,MCPWM0_TH21=150;
static unsigned MCPWM0_IO01=0x1d05,MCPWM0_IO23=13,MCPWM0_PRT,MCPWM0_FAIL012,MCPWM0_EIF;
static unsigned count,scenario;
static bool ok(void){return true;}
#ifdef V03_LOGIC_ONLY
#define LOGIC true
#else
#define LOGIC false
#endif
static BoardTrial b={.max_ticks=48000,.max_permille=100,
    .logic_only=LOGIC,.interlock_ok=ok,.cutoff_armed=ok};
const BoardTrial *board_trial(void){return &b;}
void LksProtection_ReadLocked(ProtectionSnapshot *s){
 *s=(ProtectionSnapshot){.hardware_qualified=board_trial_live(&b),.config_valid=1,
 .raw_valid=1,.fail012=0x630,.tclk=0x44,.eif=MCPWM0_EIF};}
static bool start_cutoff(void){return scenario!=8;}
static bool board_stop_pressed(void){return scenario==2 && count==6;}
uint32_t LksProtection_P0ReadRaw(void){return 0;}
static unsigned GPIO_ReadInputData(Pads *p){(void)p;return scenario==12 ? 0 : 0x2a0;}
static unsigned latch, transitions;
#define BOARD_PWM_HIGH_SIDE_PINS 0x150
#define AF0_GPIO 0
#define GPIO_Mode_IO 3
#define GPIO_PuPd_NOPULL 0
#define SYS_ModuleClockCmd(mod,en) ((void)0)
#define __DSB() ((void)0)
typedef struct {unsigned GPIO_Pin, GPIO_Mode, GPIO_PuPd;} GPIO_InitTypeDef;
#define GPIO_StructInit(x) ((void)0)
static void GPIO_Init(Pads *p,GPIO_InitTypeDef *x){
 assert(x->GPIO_Mode==GPIO_Mode_IO);
 p->PIE=p->POE=x->GPIO_Pin;
}
#define GPIO_SetBits(p,b) (latch|=(b))
#define GPIO_ResetBits(p,b) (latch&=~(b))
static unsigned GPIO_ReadOutputData(Pads *p){(void)p;return scenario==15 ? 0 : latch;}
static void GPIO_PinAFConfig(Pads *p,unsigned pin,unsigned af){
 if(!af){
    assert(((latch ^ BOARD_PWM_LOW_SIDE_PINS)&(1u<<pin))==0);
    transitions++;
    if(scenario==13)return;
    if(pin<8)p->F7654&=~(15u<<(4*(pin-4)));else p->FBA98&=~(15u<<(4*(pin-8)));
    return;
 }
 assert(!(MCPWM0_FAIL012 & 64) && pin==4+count++);
 if(pin<8)p->F7654|=af<<(4*(pin-4));else p->FBA98|=af<<(4*(pin-8));}
""" + gpio + r"""
#undef __DSB
#define __DSB() do {if((scenario==3 || scenario==16) && (MCPWM0_FAIL012&64)) MCPWM0_EIF=32; if(scenario==16 && MCPWM0_EIF) MCPWM0_FAIL012|=64;} while(0)
""" + body + r"""
#undef __DSB
#define __DSB() do {if(scenario==10) MCPWM0_FAIL012|=64; if(scenario==11) MCPWM0_TCLK|=4;} while(0)
#define MCPWM0_TCLK_BASE_CNT0_EN_BIT 4
#define SYS_Module_MCPWM0 1
#define SYS_CLK_FEN (scenario==14 ? 0 : 1)
#define SYS_ModuleClockCmd(mod,en) ((void)0)
#define LksProtection_ExitCritical(k) ((void)0)
#define TIM_TimerCmd(t,en) do {assert(!(MCPWM0_FAIL012&64) && !pads.F7654); timer_on=false;} while(0)
static unsigned MCPWM0_TCLK;
static bool cutoff_used=true, timer_on;
static ProtectionResult shutdown_mock(void){
    ProtectionResult result;
""" + off + r"""
int main(void){
 assert(!board_power_configured(&b));
 assert(board_cutoff_ticks(48000u)==48000u);
#ifdef V03_CUTOFF_WITNESS
 assert(board_cutoff_ticks(7200000u)/128u==18750u);
#else
 assert(board_cutoff_ticks(7200000u)/128u==56250u);
#endif
 assert(board_trial_live(&b)==LOGIC);
 if (!LOGIC) {
    b.measured=(CurrentCalibration){1,{{0,1000},{0,1000},{0,1000}}};
    b.max_ma=200;
    assert(board_power_configured(&b));
    b.measured.phase[2].microamps_per_code=0;
    assert(!board_power_configured(&b));
    b.measured.phase[2].microamps_per_code=1000;
    b.max_ticks=65535u*128u;
    assert(!board_power_configured(&b));
    b.max_ticks=48000;
 }
 for(scenario=0;scenario<9;scenario++){
    adc.TRIG=scenario==6?0u:ADC_TRIG_MCPWM0_T0;
    MCPWM0_TMR0=scenario==7?1u:0u;
    b.logic_only=scenario==1?!LOGIC:LOGIC;
    MCPWM0_DTH00=scenario==4?47:48;
    MCPWM0_TH11=scenario==5?151:150;
    MCPWM0_FAIL012=MCPWM0_EIF=count=0;
    board_pwm_inputs_off();
    assert((take_outputs()==PROTECTION_OK)==(scenario==0));
    if(!scenario)assert(count==6 && (MCPWM0_FAIL012&64));
    else assert(!pads.F7654 && !pads.FBA98 && !(MCPWM0_FAIL012&64));
    if(scenario==3)assert(MCPWM0_EIF==32);
 }
 scenario=16; count=0; MCPWM0_FAIL012=MCPWM0_EIF=0; transitions=0;
 assert(take_outputs()==PROTECTION_FAULT && MCPWM0_EIF==32 && (MCPWM0_FAIL012&64));
 assert(transitions==6 && !pads.F7654 && !pads.FBA98);
 for(scenario=9;scenario<=15;scenario++){
    transitions=0; latch=BOARD_PWM_HIGH_SIDE_PINS;
    timer_on=true; pads.F7654=0x3333; pads.FBA98=0x33;
    MCPWM0_FAIL012=0x670; MCPWM0_TCLK=4; MCPWM0_EIF=0x30;
    assert(shutdown_mock()==(scenario==9 ? PROTECTION_OK : PROTECTION_IO_ERROR));
    assert(timer_on==(scenario!=9) && MCPWM0_EIF==0x30);
    if(scenario==10) assert((MCPWM0_TCLK&4) && transitions==6 && !pads.F7654 && !pads.FBA98);
    if(scenario==15) assert(!transitions && pads.F7654==0x3333 && pads.FBA98==0x33);
 }
 puts("PASS six inactive mux steps, rollback with stuck MOE, bad preload refused; shutdown: normal, stuck MOE, counter, pad level, mux and clock failure; EIF preserved");
 puts("PASS mux: approved mock, wrong scope, STOP, FAIL rollback, dead time, threshold mismatch, trigger, center, cutoff start failure");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "mux.c"
    path.write_text(fixture, encoding="utf8")
    for flags in ([], ["-DV03_LOGIC_ONLY"], ["-DV03_LOGIC_ONLY", "-DV03_CUTOFF_WITNESS"]):
        exe = path.with_suffix(".exe")
        subprocess.run(["gcc", "-std=c99", "-Wall", "-Werror", *flags, "-I"+str(platform),
                        "-I"+str(board), str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
