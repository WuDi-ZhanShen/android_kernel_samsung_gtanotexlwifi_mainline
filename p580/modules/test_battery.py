#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the real P580 sample logic on the host, with no hardware I/O."""
from pathlib import Path
import re, subprocess, tempfile

here = Path(__file__).resolve().parent
src = (here / 'p580-battery.c').read_text()
header = (Path('include/linux/mfd/sm5703.h')).read_text()

def cut(start, end):
    a = src.index(start)
    return src[a:src.index(end, a)]

code = r'''
#include <assert.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#define BIT(n) (1u << (n))
#define GENMASK(h,l) ((2u << (h)) - (1u << (l)))
#define FIELD_GET(mask,v) (((mask) & (v)) >> __builtin_ctz(mask))
#define DIV_ROUND_CLOSEST(a,b) (((a) + (b)/2) / (b))
#define min(a,b) ((a)<(b)?(a):(b))
#define IS_ERR(p) (!(p))
#define mutex_lock(p) ((void)0)
#define mutex_unlock(p) ((void)0)
#define dev_info(...) ((void)0)
enum { POWER_SUPPLY_STATUS_UNKNOWN, POWER_SUPPLY_STATUS_CHARGING,
 POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_STATUS_NOT_CHARGING,
 POWER_SUPPLY_STATUS_FULL };
enum { POWER_SUPPLY_HEALTH_UNKNOWN, POWER_SUPPLY_HEALTH_GOOD,
 POWER_SUPPLY_HEALTH_OVERHEAT, POWER_SUPPLY_HEALTH_COLD,
 POWER_SUPPLY_HEALTH_OVERVOLTAGE };
enum { EXTCON_CHG_USB_DCP=1, EXTCON_CHG_USB_SDP, EXTCON_CHG_USB_CDP, EXTCON_USB };
struct mutex { int unused; };
struct delayed_work { int unused; };
struct power_supply { int events; };
struct thermal_zone_device { int unused; } tz;
static int cable=EXTCON_CHG_USB_SDP, regs[256], temp=25000, temp_error;
static int vbus=32, chg=3, limit=7, pmic_error;
static struct thermal_zone_device *thermal_zone_get_zone_by_name(const char *s) { return &tz; }
static int thermal_zone_get_temp(void *z, int *out) { *out=temp; return temp_error; }
static int extcon_get_state(void *m, int k) { return cable==k; }
static int i2c_smbus_read_word_data(void *c, unsigned reg) { return regs[reg]; }
static void power_supply_changed(struct power_supply *p) { p->events++; }
'''
for name in ('SM5703_STATUS5_VBUSOK', 'SM5703_STATUS5_VBUSOVP', 'SM5703_STATUS5_VBUSUVLO',
             'SM5703_STATUS3_DONE', 'SM5703_STATUS3_CHGON', 'SM5703_VBUSCNTL_VBUSLIMIT'):
    code += re.search(r'^#define\s+' + name + r'\s+.*$', header, re.M)[0] + '\n'
code += cut('struct p580_sample {', '/* Match the charger')
code += cut('static int charger_state(', 'static int read_charger(')
code += '''static int read_charger(struct p580_battery *chip, struct p580_sample *s) {
 return pmic_error ? POWER_SUPPLY_STATUS_UNKNOWN : charger_state(vbus, chg, limit, s);
}
'''
code += cut('static void refresh(', 'static int get_property(')
code += r'''
int main(void) {
 struct power_supply bat={0}, usb={0}, ac={0};
 struct p580_battery c={.battery=&bat, .usb=&usb, .ac=&ac};
 #define SAMPLE refresh(&c)
 #define STATUS(t) do { SAMPLE; assert(c.sample.status==POWER_SUPPLY_STATUS_##t); } while (0)
 #define HEALTH(t) do { SAMPLE; assert(c.sample.health==POWER_SUPPLY_HEALTH_##t); } while (0)
 regs[0x10]=7; regs[5]=87*256; regs[7]=1075; regs[8]=0x8020;
 STATUS(CHARGING);
 assert(c.sample.ua==-125000 && c.sample.input_limit_ua==450000 && c.sample.usb && !c.sample.ac);
 int events=bat.events;
 for(int n=1;n<10;n++){temp+=100; SAMPLE; assert(bat.events==events);}
 temp+=100; SAMPLE; assert(bat.events==events+1);
 limit=32; cable=EXTCON_CHG_USB_DCP; STATUS(CHARGING);
 assert(c.sample.input_limit_ua==1700000 && !c.sample.usb && c.sample.ac);
 limit=40; SAMPLE; assert(c.sample.input_limit_ua==2100000);
 limit=41; SAMPLE; assert(c.sample.input_limit_ua==0);
 limit=7; chg=0; STATUS(NOT_CHARGING);
 chg=8; STATUS(NOT_CHARGING); regs[5]=99*256; STATUS(FULL);
 chg=3; vbus=0; STATUS(NOT_CHARGING); assert(!c.sample.input_limit_ua);
 vbus=0xa0; STATUS(NOT_CHARGING); vbus=0x60; STATUS(NOT_CHARGING);
 vbus=32; cable=0; STATUS(DISCHARGING); assert(!c.sample.input_limit_ua);
 cable=EXTCON_CHG_USB_CDP; pmic_error=1; STATUS(NOT_CHARGING);
 regs[8]=110; STATUS(CHARGING); assert(!c.sample.input_limit_ua);
 regs[8]=0; STATUS(FULL); pmic_error=0;
 temp=50000; HEALTH(OVERHEAT); temp=45100; HEALTH(OVERHEAT); temp=45000; HEALTH(GOOD);
 temp=0; HEALTH(COLD); temp=4900; HEALTH(COLD); temp=5000; HEALTH(GOOD);
 temp_error=1; HEALTH(UNKNOWN); temp_error=0;
 regs[7]=1120; HEALTH(OVERVOLTAGE); regs[7]=0xffff; HEALTH(UNKNOWN); STATUS(UNKNOWN);
 regs[7]=1075; regs[5]=-1; STATUS(UNKNOWN); assert(!c.sample.valid);
 puts("PASS: SM5703 state/limits, source changes, slow temperature drift, hysteresis, invalid inputs and fallback");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / 'test'
    subprocess.run(['cc', '-Wall', '-Werror', '-fsanitize=undefined,address', '-fno-sanitize-recover=all',
                    '-no-pie', '-x', 'c', '-', '-o', test], input=code, text=True, check=True)
    subprocess.run([test], check=True)
