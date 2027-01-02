"""Read-only SOURCE guard for today's blocked platform, not an MCU test.

The Manager regression links a Fake, never lks_protection.c. This separate
check ties the blocked Mock scenario to actual source gates. It intentionally
fails if those gates are later changed; hardware qualification needs its own
review, not an automatic change to these expectations.
"""
from pathlib import Path
import re


def without_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def function(text, name):
    match = re.search(r"\b" + re.escape(name) + r"\s*\([^;{}]*\)\s*\{", text)
    if not match:
        raise AssertionError("Missing function: " + name)
    start = match.end()
    depth = 1
    for i in range(start, len(text)):
        depth += (text[i] == "{") - (text[i] == "}")
        if not depth:
            return text[start:i]
    raise AssertionError("Unclosed function: " + name)


def selected_source(text, *, bench=False):
    # Project sources use flat, explicit experiment guards.
    # Reject unfamiliar directives instead of silently dropping source.
    parts = re.split(r"^\s*#(?:ifdef (?:M2_P1_DYNAMIC|M4_EXTERNAL_OC_BASELINE)|ifndef LKS_BENCH_BUILD)[ \t]*$\n", text, flags=re.M)
    guards = re.findall(
        r"^\s*#(ifdef (?:M2_P1_DYNAMIC|M4_EXTERNAL_OC_BASELINE)|ifndef LKS_BENCH_BUILD)[ \t]*$",
        text, flags=re.M,
    )
    result = parts[0]
    for guard, part in zip(guards, parts[1:], strict=True):
        branch, end, tail = part.partition("#endif")
        assert end and not re.search(r"^\s*#\s*(if|elif)", branch, re.M)
        branches = re.split(r"^\s*#else[ \t]*$\n", branch, flags=re.M)
        assert len(branches) <= 2
        if guard == 'ifndef LKS_BENCH_BUILD' and not bench:
            result += branches[0]
        elif len(branches) == 2:
            result += branches[1]
        result += tail
    if not bench:
        assert not re.search(r'^\s*#\s*(?:if|ifdef|ifndef|elif|else|endif)\b', result, re.M)
    return result


def check(root):
    platform = root / 'firmware/platform/lks32mc071/lks_protection.c'
    platform_text = without_comments(platform.read_text(encoding='utf-8'))
    source = selected_source(platform_text)
    wrapper = function(source, 'LksProtection_Read')
    assert ''.join(wrapper.split()) == (
        'uint32_tkey;if(s==0)return;key=LksProtection_EnterCritical();'
        'LksProtection_ReadLocked(s);LksProtection_ExitCritical(key);')
    read = function(source, 'LksProtection_ReadLocked')
    assert 'EnterCritical' not in read and 'ExitCritical' not in read
    assert re.findall(r's->hardware_qualified\s*=\s*([^;]+);', read) == ['0u', 's->config_valid && s->raw_valid && board_trial_live(board_trial())']
    board=without_comments((root/'firmware/board/lks_evb_mvpowpre/board_init.c').read_text(encoding='utf8'))
    trial=function(board,'board_trial')
    assert '.measured={0}' in trial and '.interlock_ok=NULL' in trial
    assert 'return board_power_configured(&power) ? &power : NULL;' in trial
    assert 'TIM_TimerInitTypeDef timer = {0};' in platform_text
    assert platform_text.index('TIM_TimerStrutInit(&timer)') < platform_text.index('timer.Timer_EN=DISABLE') < platform_text.index('TIM_TimerInit(UTIMER0,&timer)')
    assert 's->raw_valid=s->raw<=1u;' in read
    assert 'if (s->config_valid && s->raw_valid) s->blockers=0u;' in read
    enable = function(source, 'LksProtection_SetMoe')
    assert 'result=take_outputs();' in enable
    assert 'board_pwm_inputs_off();' in enable
    ready=function(source,'output_ready')
    for token in ('!s.hardware_qualified','s.moe','s.eif','s.raw','MCPWM0_DTH00','MCPWM0_DTH01','board_stop_pressed()'):
        assert token in ready
    take=function(source,'take_outputs')
    assert take.index('!output_ready()')<take.index('GPIO_PinAFConfig')<take.rindex('output_ready()')<take.index('MCPWM0_FAIL012 |=')
    assert take.index('MCPWM0_FAIL012 &=')<take.index('board_pwm_inputs_off()')
    clear = function(source, 'LksProtection_ClearFail')
    assert clear.strip() == 'return PROTECTION_BLOCKED;'
    init = function(source, 'LksProtection_Init')
    assert 'return PROTECTION_OK;' in init
    assert 'LksProtection_SetMoe(0u)' in init
    assert 'MCPWM_StructInit(&cfg);' in init
    assert 'lks560_pwm_set_off_defaults(&cfg);' in init
    assert not re.search(r'cfg\.FAIL[01]_EN\s*=\s*(?:ENABLE|1)', init)
    assert not re.search(r'MCPWM0_FAIL012\s*\|=', init)
    unresolved = re.search(r'#define UNRESOLVED ([^\n]+)', source).group(1)
    for flag in ('CLOCK', 'WINDOW', 'ANALOG', 'RESTART'):
        assert 'PROTECTION_BLOCK_' + flag in unresolved
    assert 's->blockers=UNRESOLVED;' in read
    defaults = without_comments(
        (root / 'firmware/platform/lks32mc071/lks560_pwm_defaults.c')
        .read_text(encoding='utf-8'))
    assert 'FAIL1_EN' not in defaults
    # StructInit supplies FAIL1_EN=0; this is source inspection only.
    sdk = (root / 'firmware/projects/keil/lks32mc071/'
           'LKS32MC07x_Periph_Driver/Source/lks32mc07x_mcpwm.c')
    sdk_source = without_comments(sdk.read_bytes().decode('gb18030', errors='replace'))
    struct_init = function(sdk_source, 'MCPWM_StructInit')
    assert re.search(r'memset\(MCPWM_InitStruct,\s*0,', struct_init)
    # Initial diagnostic bench cannot silently claim an injection test PASS.
    bench = selected_source(without_comments(
        (root / 'firmware/tests/bench_cmp_fail/bench_cmp_fail.c')
        .read_text(encoding='utf-8')), bench=True
    )
    assert 'BENCH_PASS' not in bench
    for name in ('raw', 'hardware_fail', 'latch', 'clear_run'):
        assert f'bench_cmp_fail_report.{name}=BENCH_BLOCKED;' in bench
    assert 'Protection_RequestRun(' not in bench
    # Keil merges file lists across targets. A missing file entry is insufficient.
    import xml.etree.ElementTree as ET
    project = ET.parse(root / 'firmware/projects/keil/lks32mc071/LK_StdPeriph.uvprojx')
    targets = project.findall('.//Targets/Target')
    assert {t.findtext('TargetName') for t in targets} == {
        'Linko 07x Project', 'Linko 07x Project_ac6', 'U CMP Isolated',
        'VGS Isolated', 'Motor Control',
    }
    for target in targets:
        name = target.findtext('TargetName')
        motor = name in ('U CMP Isolated', 'VGS Isolated', 'Motor Control')
        files = [f.findtext('FilePath') for f in target.findall('Groups/Group/Files/File')
                 if f.findtext('FileOption/CommonProperty/IncludeInBuild') != '0']
        if name == 'Motor Control':
            assert any(f.endswith('\\lks_protection.c') for f in files)
            assert any(f.endswith('\\lks32mc07x_clu.c') for f in files)
        assert any('motor_runtime.c' in f for f in files) == (name == 'Motor Control')
        for component in ('motor_main.c', 'lks_motor_pwm.c'):
            assert any(component in f for f in files) == (name == 'Motor Control')
        if motor:
            assert all('bench' not in f.lower() for f in files)
            isolated = name in ('U CMP Isolated', 'VGS Isolated')
            assert any('motor_isolated.c' in f for f in files) == isolated
            if not isolated:
                assert all('\\tests\\' not in f.lower() for f in files)
            defines = {
                'Motor Control': '',
                'U CMP Isolated': 'MOTOR_U_CMP_DIAG',
                'VGS Isolated': 'MOTOR_U_CMP_DIAG,MOTOR_VGS_DIAG',
            }[name]
            assert target.findtext('.//Cads/VariousControls/Define') == defines
    runtime = without_comments((root / 'firmware/application/motor_runtime.c').read_text())
    assert 'MCPWM0_FAIL012' not in runtime
    platform_source = without_comments(platform.with_name('lks_motor_pwm.c').read_text(encoding='utf-8'))
    stage = function(platform_source, 'lks_motor_pwm_stage')
    forbidden_write = r'\bMCPWM0_(?:CNT0|TCLK|FAIL012)\s*(?:[|&^+\-]?=(?!=)|\+\+|--)'
    for example in ('MCPWM0_FAIL012 |= 1;', 'MCPWM0_FAIL012=1;', 'MCPWM0_CNT0 = 0;'):
        assert re.search(forbidden_write, example), example
    assert not re.search(forbidden_write, stage)
    print('PASS: blocked platform SOURCE guard (not hardware): '
          'no power profile, FAIL1 armed separately, '
          'power RUN/MOE/CLEAR blocked; P0-P4 not executed', flush=True)


if __name__ == '__main__':
    check(Path(__file__).resolve().parents[2])
