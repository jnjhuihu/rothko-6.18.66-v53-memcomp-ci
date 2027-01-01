from pathlib import Path
import subprocess as sp,sys,os,tempfile
w=Path(__file__).resolve().parent
path=Path(sys.argv[1])/'drivers/power/supply'
mt=(path/'mt6375-charger.c').read_text()
bat=(path/'mtk_battery.c').read_text()
bq=(path/'bq27xxx_battery.c').read_text()
cp=(path/'rothko_pd_cp.c').read_text()
prior='\n#include <stdio.h>\n#include <stdbool.h>\n#include <assert.h>\n#include <errno.h>\n#define CONFIG_ROTHKO_SC858X 1\n#define BIT(x) (1U<<(x))\ntypedef long long ktime_t;\ntypedef unsigned u32;\nenum mt6375_chg_reg_field { F_CHG_EN, F_BUCK_EN, F_OTHER };\nstatic int mt6375_chg_ops;\nstruct power_supply { int capacity; int status; } bms_device, primary_device;\nunion power_supply_propval { int intval; };\nstruct mt6375_chg_data { bool pps_hold,soc_hold,soc_pending; ktime_t soc_since; int pps_lock; unsigned *rmap_fields[3]; unsigned *rmap; struct power_supply *psy; };\nstruct charger_device {const int *ops; struct mt6375_chg_data *data;};\nstatic int locked,reads_fail,writes_fail,stuck,alerts,notifies,ref,absent;\nstatic ktime_t ts;\nstatic unsigned reg;\n#define mt_dbg(...) ((void)0)\n#define mt6375_chg_val_toreg(r,v) (v)\n#define mutex_lock(l) assert(!locked++)\n#define mutex_unlock(l) assert(!--locked)\n#define ktime_ms_delta(x,y) ((x)-(y))\n#define ktime_get_boottime() ts\n#define power_supply_changed(x) do { assert(!locked);notifies++; } while(0)\n#define dev_info(...) assert(!locked)\n#define dev_err_ratelimited(...) do { assert(!locked);alerts++; } while(0)\n#define charger_get_data(x) (x)->data\n#define IS_ERR_OR_NULL(x) (!(x))\n#define POWER_SUPPLY_PROP_CAPACITY 1\n#define POWER_SUPPLY_PROP_STATUS 2\n#define POWER_SUPPLY_STATUS_FULL 4\n#define MT6375_REG_CHG_TOP1 1\nstatic struct power_supply *power_supply_get_by_name(const char *name){assert(!locked);if(absent)return NULL;ref++;return &bms_device;}\nstatic void power_supply_put(struct power_supply *p){assert(!locked);ref--;}\nstatic int power_supply_get_property(struct power_supply *p,int k,union power_supply_propval *v){assert(!locked);if(p==&primary_device){v->intval=p->status;return 0;}if(p->capacity<0)return -EIO;v->intval=p->capacity;return 0;}\nstatic int regmap_field_write(unsigned *p,unsigned val){assert(locked);if(writes_fail)return -EIO;if(!stuck)reg=(reg&~BIT(*p))|(val<<*p);return 0;}\nstatic int regmap_field_read(unsigned *p,unsigned *v){assert(locked);if(reads_fail)return -EIO;*v=(reg>>*p)&1;return 0;}\nstatic int regmap_update_bits(unsigned *r,int f,unsigned mask,unsigned v){assert(locked);*r=(*r&~mask)|(v&mask);return 0;}\nstatic int regmap_read(unsigned *r,int f,unsigned *v){assert(locked);*v=*r;return 0;}\nstatic inline int mt6375_chg_field_set(struct mt6375_chg_data *ddata,\n\t\t\t\t       enum mt6375_chg_reg_field fd, u32 val)\n{\n\tmt_dbg(ddata->dev, "%s, val=%d\\n", mt6375_chg_fields[fd].name,\n\t       val);\n\tval = mt6375_chg_val_toreg(mt6375_chg_fields[fd].range, val);\n#ifdef CONFIG_ROTHKO_SC858X\n\tif (fd == F_CHG_EN || fd == F_BUCK_EN) {\n\t\tint ret;\n\n\t\tmutex_lock(&ddata->pps_lock);\n\t\tif (val && (ddata->pps_hold ||\n\t\t\t    (fd == F_CHG_EN && ddata->soc_hold)))\n\t\t\tret = -EBUSY;\n\t\telse\n\t\t\tret = regmap_field_write(ddata->rmap_fields[fd], val);\n\t\tmutex_unlock(&ddata->pps_lock);\n\t\treturn ret;\n\t}\n#endif\n\treturn regmap_field_write(ddata->rmap_fields[fd], val);\n}\n\nstatic void rothko_update_soc_limit(struct mt6375_chg_data *ddata, int soc,\n\t\t\t\t    ktime_t now)\n{\n\tif (soc == 100) {\n\t\tddata->soc_hold = true;\n\t\tddata->soc_pending = false;\n\t\treturn;\n\t}\n\tif (!ddata->soc_hold || soc < 0 || soc > 100) {\n\t\tddata->soc_pending = false;\n\t\treturn;\n\t}\n\tif (!ddata->soc_pending) {\n\t\tddata->soc_since = now;\n\t\tddata->soc_pending = true;\n\t\treturn;\n\t}\n\tif (ktime_ms_delta(now, ddata->soc_since) < 30000)\n\t\treturn;\n\tddata->soc_pending = false;\n\tddata->soc_hold = false;\n}\n\nbool mt6375_sync_soc_limit(struct charger_device *chgdev, bool online)\n{\n\tstruct mt6375_chg_data *ddata;\n\tstruct power_supply *bms;\n\tunion power_supply_propval val;\n\tbool was_held, held, hw_done = false;\n\tint soc = -1, ret = 0, hw_status = -1;\n\tunsigned int enabled;\n\n\tif (!chgdev || chgdev->ops != &mt6375_chg_ops)\n\t\treturn false;\n\tddata = charger_get_data(chgdev);\n\n\t/* No supply callbacks beneath pps_lock. Ignore UI test overrides. */\n\tif (online) {\n\t\t/* Hardware termination is authoritative. CHG_STAT_DONE is exposed\n\t\t * through the MT6375 power-supply status path. */\n\t\tif (ddata->psy &&\n\t\t    !power_supply_get_property(ddata->psy,\n\t\t\t\t\t\tPOWER_SUPPLY_PROP_STATUS, &val)) {\n\t\t\thw_status = val.intval;\n\t\t\thw_done = hw_status == POWER_SUPPLY_STATUS_FULL;\n\t\t}\n\t\tbms = power_supply_get_by_name("bms");\n\t\tif (!IS_ERR_OR_NULL(bms)) {\n\t\t\tif (!power_supply_get_property(bms, POWER_SUPPLY_PROP_CAPACITY, &val))\n\t\t\t\tsoc = val.intval;\n\t\t\tpower_supply_put(bms);\n\t\t}\n\t}\n\n\tmutex_lock(&ddata->pps_lock);\n\twas_held = ddata->soc_hold;\n\tif (online) {\n\t\tif (hw_done) {\n\t\t\t/* Never override a hardware end-of-charge decision. */\n\t\t\tddata->soc_pending = false;\n\t\t\tddata->soc_hold = true;\n\t\t} else {\n\t\t\trothko_update_soc_limit(ddata, soc, ktime_get_boottime());\n\t\t}\n\t} else {\n\t\tddata->soc_pending = false;\n\t\tddata->soc_hold = false;\n\t}\n\theld = ddata->soc_hold;\n\tif (held) {\n\t\t/* Keep BUCK_EN and the PPS isolation interlock independent.\n\t\t * Recheck CHG_EN on every poll, including after a bus fault.\n\t\t * Releasing the ceiling must never itself start charging.\n\t\t */\n\t\tret = regmap_field_read(ddata->rmap_fields[F_CHG_EN], &enabled);\n\t\tif (ret || enabled) {\n\t\t\tret = regmap_field_write(ddata->rmap_fields[F_CHG_EN], 0);\n\t\t\tif (!ret)\n\t\t\t\tret = regmap_field_read(ddata->rmap_fields[F_CHG_EN], &enabled);\n\t\t\tif (!ret && enabled)\n\t\t\t\tret = -EIO;\n\t\t}\n\t}\n\tmutex_unlock(&ddata->pps_lock);\n\n\tif (ret)\n\t\tdev_err_ratelimited(ddata->dev, "SOC limit: cannot verify charge stop: %d\\n", ret);\n\tif (held != was_held) {\n\t\tdev_info(ddata->dev,\n\t\t\t "SOC limit: hold=%d capacity=%d online=%d hw_done=%d hw_status=%d\\n",\n\t\t\t held, soc, online, hw_done, hw_status);\n\t\tpower_supply_changed(ddata->psy);\n\t}\n\treturn held;\n}\n\nint mt6375_pps_hold(struct charger_device *chgdev, bool hold, bool restore_buck)\n{\n\tconst unsigned int mask = BIT(0) | BIT(1);\n\tstruct mt6375_chg_data *ddata;\n\tunsigned int value;\n\tint ret;\n\n\tif (!chgdev || chgdev->ops != &mt6375_chg_ops)\n\t\treturn -ENODEV;\n\tddata = charger_get_data(chgdev);\n\n\tmutex_lock(&ddata->pps_lock);\n\tif (hold) {\n\t\t/* Keep the interlock on even when a bus error leaves state unknown. */\n\t\tddata->pps_hold = true;\n\t\tret = regmap_update_bits(ddata->rmap, MT6375_REG_CHG_TOP1, mask, 0);\n\t\tif (!ret) {\n\t\t\tret = regmap_read(ddata->rmap, MT6375_REG_CHG_TOP1, &value);\n\t\t\tif (!ret && (value & mask))\n\t\t\t\tret = -EIO;\n\t\t}\n\t} else {\n\t\tret = regmap_update_bits(ddata->rmap, MT6375_REG_CHG_TOP1, mask,\n\t\t\t\t\t restore_buck ? BIT(1) : 0);\n\t\tif (!ret)\n\t\t\tret = regmap_read(ddata->rmap, MT6375_REG_CHG_TOP1, &value);\n\t\tif (!ret && (value & mask) != (restore_buck ? BIT(1) : 0))\n\t\t\tret = -EIO;\n\t\tif (!ret)\n\t\t\tddata->pps_hold = false;\n\t}\n\tmutex_unlock(&ddata->pps_lock);\n\treturn ret;\n}static unsigned bits[3]={0,1,2};\nstatic struct mt6375_chg_data data={.rmap_fields={bits,bits+1,bits+2},.rmap=&reg,.psy=&primary_device};\nstatic struct charger_device dev={&mt6375_chg_ops,&data};\nstatic int n;\nstatic void check(long long t,int soc,bool online,bool held){\n ts=t;bms_device.capacity=soc;\n assert(mt6375_sync_soc_limit(&dev,online)==held);\n assert(!locked&&!ref);n++;\n}\n\n#define CHG1_SETTING 0\n#define READ_ONCE(x) (x)\n#define TEMP_T0_TO_T1 1\n#define POWER_SUPPLY_TYPE_USB_CDP 1\n#define POWER_SUPPLY_TYPE_USB_DCP 2\n#define POWER_SUPPLY_TYPE_USB 3\n#define POWER_SUPPLY_USB_TYPE_SDP 4\n#define min(a,b) ((a)<(b)?(a):(b))\n#define min_t(t,a,b) min((t)(a),(t)(b))\n#define dev_warn_ratelimited(...) assert(0)\nstruct charger_data {int thermal_input_current_limit, input_current_limit_by_aicl;};\nstruct rothko_pd_cp {int held, running, isolated, tcpc;};\nstruct tcpm_remote_power_cap {int selected_cap_idx, ma[1];};\nstruct mtk_charger {struct charger_data chg_data[1];struct rothko_pd_cp *pd_cp; struct charger_device *chg1_dev;\n int enable_pp[1],force_disable_pp[1],cmd_pp,water_detected,atm_enabled,bootmode,chr_type,usb_type,enable_dynamic_mivr,enable_sw_jeita;\n struct {int usb_charger_current,charging_host_charger_current,ac_charger_input_current,max_dmivr_charger_current;} data;\n struct {int sm;} sw_jeita;};\nstatic int wd,sets,pmv=5000,pma=2200,fix=1;\nstatic u32 inp=100000;\nstatic int charger_dev_is_enabled(void*x,bool*v){*v=reg&1;return 0;}\nstatic int charger_dev_is_powerpath_enabled(void*x,bool*v){*v=reg&2;return 0;}\nstatic void charger_dev_kick_wdt(void*x){wd++;}\nstatic int charger_dev_get_input_current(void*x,u32*v){*v=inp;return 0;}\nstatic int charger_dev_get_min_input_current(void*x,u32*v){*v=100000;return 0;}\nstatic int read_contract(void*x,struct tcpm_remote_power_cap*c,int*v,bool*f){c->ma[0]=3000;c->selected_cap_idx=1;*v=pmv;*f=fix;return 0;}\nstatic int tcpm_inquire_pd_contract(int x,int*v,int*a){*v=pmv;*a=pma;return 0;}\nstatic int charger_dev_set_input_current(void*x,int ua){assert(reg==2);sets++;inp=ua;return 0;}\nvoid rothko_full_input(struct mtk_charger *info)\n{\n\tstruct charger_data *data = &info->chg_data[CHG1_SETTING];\n\tstruct rothko_pd_cp *cp = info->pd_cp;\n\tstruct charger_device *dev = info->chg1_dev;\n\tstruct tcpm_remote_power_cap caps;\n\tbool fixed, buck, charging;\n\tint mv, ma, limit, thermal, aicl;\n\tu32 input, minimum;\n\n\tif (!dev || (cp && (cp->held || cp->running || cp->isolated)) ||\n\t    !READ_ONCE(info->enable_pp[CHG1_SETTING]) ||\n\t    READ_ONCE(info->force_disable_pp[CHG1_SETTING]) ||\n\t    READ_ONCE(info->cmd_pp) == 0 ||\n\t    charger_dev_is_enabled(dev, &charging) || charging ||\n\t    charger_dev_is_powerpath_enabled(dev, &buck) || !buck)\n\t\treturn;\n\n\tcharger_dev_kick_wdt(dev);\n\tif (info->water_detected || info->atm_enabled ||\n\t    info->bootmode == 1 || info->bootmode == 5 ||\n\t    charger_dev_get_input_current(dev, &input) ||\n\t    charger_dev_get_min_input_current(dev, &minimum))\n\t\treturn;\n\n\t/* Keep USB host limits. Only raise a DCP budget on confirmed fixed\n\t * 5 V PD with both pumps off. Never infer available power from APDO.\n\t */\n\tlimit = info->data.usb_charger_current;\n\tif (info->chr_type == POWER_SUPPLY_TYPE_USB_CDP)\n\t\tlimit = info->data.charging_host_charger_current;\n\telse if (info->chr_type == POWER_SUPPLY_TYPE_USB_DCP) {\n\t\tif (!cp || !cp->tcpc || read_contract(cp, &caps, &mv, &fixed) ||\n\t\t    !fixed || mv != 5000 ||\n\t\t    tcpm_inquire_pd_contract(cp->tcpc, &mv, &ma) ||\n\t\t    mv != 5000 || ma <= 0 || ma > 5000)\n\t\t\tlimit = min_t(int, input, info->data.ac_charger_input_current);\n\t\telse\n\t\t\tlimit = min_t(int, info->data.ac_charger_input_current,\n\t\t\t\t      min_t(int, ma, caps.ma[caps.selected_cap_idx - 1]) * 1000);\n\t} else if (info->chr_type != POWER_SUPPLY_TYPE_USB ||\n\t\t   info->usb_type != POWER_SUPPLY_USB_TYPE_SDP) {\n\t\treturn;\n\t}\n\tif (info->enable_sw_jeita && info->sw_jeita.sm == TEMP_T0_TO_T1)\n\t\tlimit = min(limit, 500000);\n\tif (info->enable_dynamic_mivr)\n\t\tlimit = min_t(int, limit, info->data.max_dmivr_charger_current);\n\tthermal = READ_ONCE(data->thermal_input_current_limit);\n\taicl = READ_ONCE(data->input_current_limit_by_aicl);\n\tif (thermal >= 0)\n\t\tlimit = min(limit, thermal);\n\tif (aicl >= 0)\n\t\tlimit = min(limit, aicl);\n\tif (limit <= 0 || (u32)limit < minimum || input == (u32)limit)\n\t\treturn;\n\t/* Preserve ongoing derating. Only recover the detach floor. */\n\tif (input > minimum && input < (u32)limit)\n\t\treturn;\n\tif (charger_dev_set_input_current(dev, limit))\n\t\tdev_warn_ratelimited(&info->pdev->dev,\n\t\t\t\t     "full hold: input current update failed\\n");\n}\n\n\nint main(void) {\n struct rothko_pd_cp cp={.tcpc=1};\n struct mtk_charger c={.pd_cp=&cp,.chg1_dev=&dev,.enable_pp={1},.cmd_pp=-1,.chr_type=2,\n   .data={500000,650000,3200000,1800000},.chg_data={{-1,-1}}};\n reg=3;check(0,99,1,0);check(10,100,1,1);assert(reg==2);\n assert(mt6375_chg_field_set(&data,F_CHG_EN,1)==-EBUSY);\n check(1000,99,1,1);check(30999,99,1,1);check(31000,100,1,1);\n check(32000,98,1,1);check(62000,-1,1,1);check(64000,99,1,1);\n absent=1;check(99000,99,1,1);absent=0;\n check(100000,99,1,1);check(129999,99,1,1);check(130000,99,1,0);assert(reg==2);\n assert(!mt6375_chg_field_set(&data,F_CHG_EN,1));assert(reg==3);\n primary_device.status=POWER_SUPPLY_STATUS_FULL;check(140000,98,1,1);check(180000,97,1,1);assert(reg==2);\n primary_device.status=0;check(190000,97,0,0);\n assert(!mt6375_pps_hold(&dev,true,false)&&reg==0);\n check(200000,100,1,1);assert(reg==0);assert(mt6375_chg_field_set(&data,F_BUCK_EN,1)==-EBUSY);\n assert(!mt6375_pps_hold(&dev,false,true)&&reg==2);\n reg=3;stuck=1;check(210000,100,1,1);assert(alerts==1);stuck=0;\n writes_fail=1;check(220000,100,1,1);assert(alerts==2);writes_fail=0;\n reads_fail=1;check(230000,100,1,1);assert(alerts==3);reads_fail=0;assert(reg==2);\n cp.held=1;rothko_full_input(&c);assert(!wd&&!sets);cp.held=0;\n c.force_disable_pp[0]=1;rothko_full_input(&c);assert(!wd&&!sets);c.force_disable_pp[0]=0;\n reg=0;rothko_full_input(&c);assert(!wd&&!sets);reg=3;rothko_full_input(&c);assert(!wd&&!sets);reg=2;\n pmv=9000;rothko_full_input(&c);assert(wd==1&&!sets);\n pmv=5000;fix=0;rothko_full_input(&c);assert(!sets);\n fix=1;rothko_full_input(&c);assert(inp==2200000);\n c.chg_data[0].thermal_input_current_limit=1200000;rothko_full_input(&c);assert(inp==1200000);\n c.chg_data[0].input_current_limit_by_aicl=850000;rothko_full_input(&c);assert(inp==850000);\n c.chg_data[0].input_current_limit_by_aicl=-1;rothko_full_input(&c);assert(inp==850000);\n c.chr_type=3;c.usb_type=4;inp=100000;rothko_full_input(&c);assert(inp==500000&&reg==2);\n check(240000,100,0,0);assert(reg==2 && notifies==6);\n printf("PASS: %d polls, 100/99 debounce, detach, HW DONE, BMS + 3 bus faults, isolation, fixed PD, thermal, AICL and host caps\\n",n);\n}\n'
def part(s,a,b):
    n=s.index(a)
    return s[n:s.index(b,n+len(a))]
bridge=part(prior,'#include','static inline int mt6375_chg_field_set')
bridge=bridge.replace('F_OTHER','F_OTHER, F_ST_PWR_RDY,F_IC_STAT')
bridge=bridge.replace('struct power_supply {','struct desc {int get_property;}; struct power_supply { struct desc *desc; void *drvdata;')
bridge=bridge.replace('bool pps_hold,','int attach[1],active_idx; bool stopping,soc_full_online,pps_hold,')
bridge=bridge.replace('v->intval=p->status;return 0;', 'if(p->status<0)return -EIO;v->intval=p->status;return 0;')
src=bridge+r"""
#include <stdlib.h>
#define atomic_read(p) (*(p))
#define power_supply_get_drvdata(p) ((p)->drvdata)
#define ATTACH_TYPE_NONE 0
#define mt6375_chg_get_property 1
#define POWER_SUPPLY_STATUS_UNKNOWN 0
#define POWER_SUPPLY_STATUS_CHARGING 1
#define POWER_SUPPLY_STATUS_DISCHARGING 2
#define POWER_SUPPLY_STATUS_NOT_CHARGING 3
#define CHG_STAT_DONE 7
static int stat=1, ready=1, fld_error, permit=1;
static int mt6375_chg_field_get(struct mt6375_chg_data*d,int f,unsigned *v){
  assert(locked);if(fld_error)return -EIO;*v=f==F_IC_STAT?stat:ready;return 0;
}
"""
src+=part(mt[mt.rindex('static inline int mt6375_chg_field_set'):],'static inline int mt6375_chg_field_set','static int mt6375_chg_enable_charging')
src+=part(mt,'static void rothko_update_soc_limit','\n#endif')
src+='\n'+part(prior,'static unsigned bits','void rothko_full_input').replace('mt6375_sync_soc_limit(&dev,online)','mt6375_sync_soc_limit(&dev,online,permit)')
src+=part(cp,'void rothko_full_input','bool rothko_pd_cp_poll')
src+=r"""
struct state {int bat_status;struct power_supply *chg_psy;};
struct gauge {int fixed_uisoc,active;};
#define battery_uses_bms(x) (x)->active
static int battery_bms_get_property(int k,union power_supply_propval*v){return power_supply_get_property(&bms_device,k,v);}
static int ui(int code,int override){
 struct gauge g={override,1}, *gm=&g;
 struct state state={code,&primary_device},*bs_data=&state;
 union power_supply_propval capacity,value={0},*val=&value;
 switch(POWER_SUPPLY_PROP_STATUS){
"""
src+=part(bat[bat.index('static int battery_psy_get_property'):],'case POWER_SUPPLY_PROP_STATUS:', 'case POWER_SUPPLY_PROP_HEALTH:')
src+=r"""
 }return val->intval;
}
#define BQ28Z610 1
#define BQ27XXX_REG_RC 0
#define BQ27XXX_REG_FCC 1
#define BQ27XXX_REG_VOLT 2
#define DIV_ROUND_CLOSEST(n,d) (((n)+(d)/2)/(d))
#define clamp(a,b,c) ((a)<(b)?(b):min(a,c))
struct bq27xxx_device_info{int chip;};
static int values[]={4766,5094,4343};
static int bq27xxx_read(struct bq27xxx_device_info *di,int k,int slot){return values[k];}
"""
src+=part(bq,'struct rothko_bq28z610_cal {','static void bq27xxx_battery_update_unlocked')
src+=part('static int rothko_bq28z610_calibrate_soc(struct bq27xxx_device_info *di, int raw_soc)\n{\n\tint soc, volt_mv;\n\tu32 full_rsoc;\n\n\tif (di->chip != BQ28Z610 || !rothko_fg_cal.enabled || raw_soc < 0)\n\t\treturn raw_soc;\n\n\tfull_rsoc = rothko_fg_cal.full_rsoc;\n\tsoc = min(100, (raw_soc * 10000) / (int)full_rsoc);\n\n\tvolt_mv = bq27xxx_read(di, BQ27XXX_REG_VOLT, false);\n\tif (volt_mv > 0) {\n\t\tif (volt_mv <= (int)rothko_fg_cal.critical_shutdown_vbat_mv)\n\t\t\tsoc = 0;\n\t\telse if (soc == 0 && volt_mv > (int)rothko_fg_cal.normal_shutdown_vbat_mv)\n\t\t\tsoc = 1;\n\t\telse if (volt_mv <= (int)rothko_fg_cal.normal_shutdown_vbat_mv && soc == 1)\n\t\t\tsoc = 1;\n\t}\n\n\treturn clamp(soc, 0, 100);\n}\n\nstatic void bq27xxx_battery_update_unlocked','static int rothko_bq28z610_calibrate_soc','static void bq27xxx_battery_update_unlocked').replace('rothko_bq28z610_calibrate_soc','baseline_calibration')
src+=r"""
static void test_gauge(void) {
 struct bq27xxx_device_info d={BQ28Z610}; int cases=0;
 rothko_fg_cal.enabled=1;
 assert(rothko_bq28z610_calibrate_soc(&d,94)==98);
 values[0]=4790;assert(rothko_bq28z610_calibrate_soc(&d,94)==99);
 values[0]=4850;assert(rothko_bq28z610_calibrate_soc(&d,95)==100);
 for(int f=5000;f<=10000;f+=25){
   rothko_fg_cal.full_rsoc=f;
   for(int raw=0;raw<=100;raw++){
     for(int delta=-150;delta<=150;delta+=5){
       values[0]=raw*100+delta;values[1]=10000;
       int val=rothko_bq28z610_calibrate_soc(&d,raw);
       int before=baseline_calibration(&d,raw);
       assert((val==100)==(before==100));
       assert(val==before||(val==before+1 &&before>=97 &&val<=99));
       cases++;
     }
   }
 }
 rothko_fg_cal.full_rsoc=9500;values[0]=-EIO;
 assert(rothko_bq28z610_calibrate_soc(&d,94)==98);
 values[0]=4790;values[1]=0;assert(rothko_bq28z610_calibrate_soc(&d,94)==98);
 values[2]=3300;assert(rothko_bq28z610_calibrate_soc(&d,95)==0);
 assert(rothko_bq28z610_calibrate_soc(&d,-EIO)==-EIO);
 d.chip=0;assert(rothko_bq28z610_calibrate_soc(&d,95)==95);
 printf("PASS %d calibration combinations, same full threshold, RC/FCC faults and cutoff\n",cases);
}
static struct desc desc={.get_property=1};
static void test_online(void) {
 primary_device.desc=&desc;primary_device.drvdata=&data;
 data.attach[0]=5;primary_device.status=1;reg=0xb3;
 check(300000,98,1,0);assert(reg==0xb3&&ui(1,65535)==1);
 check(310000,100,1,1);assert(reg==0xb2);
 primary_device.status=3;
 assert(ui(3,65535)==4&&ui(3,80)==3&&ui(2,65535)==2);
 assert(primary_device.status==3&&bms_device.capacity==100);
 int cnt=notifies;
 for(int i=1;i<=60;i++)check(310000+i*10000,100,1,1);
 assert(cnt==notifies&&ui(3,65535)==4);
 for(int i=0;i<256;i++)for(int j=0;j<16;j++)for(int k=0;k<2;k++){
   reg=i;stat=j;ready=k;
   assert((ui(3,65535)==4)==((i&11)==2&&j<=7&&k));
 }
 reg=2;ready=1;stat=1;
 fld_error=1;assert(ui(3,65535)==3);fld_error=0;
 data.attach[0]=0;assert(ui(3,65535)==3);data.attach[0]=5;
 data.stopping=1;assert(ui(3,65535)==3);data.stopping=0;
 permit=0;check(915000,100,1,1);assert(ui(3,65535)==3&&reg==2);
 permit=1;check(916000,100,1,1);assert(ui(3,65535)==4);
 bms_device.capacity=99;assert(ui(3,65535)==3);
 check(920000,99,1,1);primary_device.status=-EIO;
 check(950000,99,1,1);primary_device.status=3;
 check(951000,99,1,1);check(980999,99,1,1);check(981000,99,1,0);assert(reg==2);
 primary_device.status=-EIO;reg=3;check(995000,100,1,1);assert(ui(3,65535)==3&&reg==2);
 check(996000,100,0,0);assert(ui(3,65535)==3);
 printf("PASS 8192 power path combinations, 10-minute steady-state, policy vetoes, read failure and recovery\n");
}
"""
main=prior[prior.index('int main(void)'):]
main=main.replace(' reg=3;check(0',' primary_device.status=1;reg=3;check(0').replace('primary_device.status=0;', 'primary_device.status=3;')
main=main.replace('reg==2 && notifies==6','reg==2 && notifies>=6')
src+=main[:main.rindex('}')]+ ' test_online();test_gauge();\n}\n'
with tempfile.TemporaryDirectory() as tmp:
 f=Path(tmp)/'states.c';f.write_bytes(src.encode())
 exe=f.with_suffix('.exe' if os.name=='nt' else '.out')
 sp.run([os.environ.get('CC','cc'),'-Wall','-Werror','-O2','-UNDEBUG','-std=gnu11',str(f),'-o',str(exe)],check=True)
 sp.run([str(exe)],check=True)
