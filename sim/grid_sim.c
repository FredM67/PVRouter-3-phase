/*
 * grid_sim - runs the PVRouter firmware on a simulated 3-phase grid
 *
 * The production firmware (firmware.elf) runs in simavr, an ATmega328P emulator.
 * grid_sim feeds its 6 ADC channels with 50 Hz voltage and current waves computed
 * at the exact CPU cycle of each conversion, and models the loads driven by the
 * firmware's output pins: when a load conducts, its power is taken from the surplus
 * of its phase, which the firmware then measures.
 *
 * Loads are driven through zero-crossing triac drivers: a pin change only takes
 * effect at the next zero crossing of the load's own phase.
 *
 * An RFM69 radio model sits on the SPI bus (chip select D10). Remote loads are
 * driven by an ideal receiver: each frame sent to their node sets them from the
 * payload's bits once it has been sent, and they drop out when no frame arrives
 * within the receiver's link timeout, like RemoteLoadReceiver does.
 *
 * DS18B20 temperature sensors can sit on a 1-Wire bus (ds18b20.c): the firmware reads them as on
 * the board, and the timing of its bus I/O against the mains cycle is measured.
 *
 * Measured: ADC conversion period, ADC ISR duration (cycle-exact), delay of its ADMUX write, load switching,
 * RF frames, grid import/export energy, 1-Wire bus timing, the temperatures reported, and the firmware's
 * own serial output.
 *
 * Usage: grid_sim [-q] [-t trace.csv] [-e events.csv] firmware.elf scenario.scn
 *
 * Copyright (c) 2026 Frédéric Metrich
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <libgen.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avr_adc.h"
#include "avr_ioport.h"
#include "avr_uart.h"
#include "ds18b20.h"
#include "rfm69.h"
#include "sim_avr.h"
#include "sim_core.h"
#include "sim_elf.h"
#include "sim_interrupts.h"

#define F_CPU 16000000UL
#define ADC_VECTOR 21                  /* ADC_vect on the ATmega328P */
#define ADC_CYCLES_PER_CONVERSION 1664 /* 13 ADC clocks at F_CPU / 128 */
#define ADC_MID_COUNTS 511.5           /* bias of the analog front end */
#define ADC_MAX_SWING 510.0            /* counts, either side of the bias */
#define ADMUX_ADDR 0x7C                /* ADMUX in the data space of the ATmega328P */
#define ADC_CLOCK_CYCLES 128           /* one ADC clock at F_CPU / 128 */
#define AVCC_MV 5000.0                 /* old board: ADC reference AVCC, the 5 V supply */
#define INTERNAL_REF_MV 1100.0         /* new board: internal 1.1 V reference */
#define NO_OF_PHASES 3
#define ADC_SEQUENCE_SETTLING (2 * 2 * NO_OF_PHASES) /* conversions ignored after the ADC starts */

#define MAX_LOADS 8
#define MAX_POINTS 512
#define MAX_EXPECTS 128
#define MAX_INPUTS 16
#define MAX_RF_NODES 8

#define MAX_RECEIVERS 8
#define MAX_RECEIVER_PINS 8
#define MAX_RF_DROPS 16
#define MAX_TEMPERATURES 8 /* T1 to T8 of the datalog */

#define RF_CS_PORT 'B' /* D10 */
#define RF_CS_BIT 2
#define RF_IRQ_PORT 'D' /* D2, INT0 */
#define RF_IRQ_BIT 2

/* ------------------------------------------------------------------------- */
/* scenario                                                                    */

typedef struct
{
  double t;
  double surplus[NO_OF_PHASES]; /* W available before the router's loads, > 0 = export */
} point_t;

typedef enum
{
  EXPECT_PIN,         /* expect <t> pin <p> on|off   or   expect <t> remote <node> <bit> on|off */
  EXPECT_GRID_AVG,    /* expect <t0> <t1> grid_avg <min> <max>  (W, import > 0, all phases) */
  EXPECT_ISR_MAX,     /* expect isr_max <cycles> */
  EXPECT_MIN_SETS,    /* expect min_sample_sets <n>  (lowest value reported by the firmware) */
  EXPECT_OVERRUNS,    /* expect isr_overruns <n>  (ISR calls longer than one conversion, at most) */
  EXPECT_MISFILED,    /* expect misfiled_samples <n>  (conversions filed under the wrong channel, at most) */
  EXPECT_ADMUX,       /* expect admux_delay_min <cycles>  (ADMUX written by the ISR this long after its conversion started, at least) */
  EXPECT_ADMUX_MAX,   /* expect admux_delay_max <cycles>  (the same, at most: the ceiling of a build with 1-Wire transactions) */
  EXPECT_RF_GAP,      /* expect rf_max_gap <node> <s>  (longest silence towards a node, once it got a frame) */
  EXPECT_RF_LOST,     /* expect rf_links_lost <node> <min> <max>  (times the node's receiver lost the link) */
  EXPECT_SWITCHES,    /* expect switches <pin> <min> <max>  (switch-ons of a load or relay) */
  EXPECT_MIN_ON,      /* expect min_on <pin> <s>  (shortest complete ON period, at least) */
  EXPECT_MIN_OFF,     /* expect min_off <pin> <s>  (shortest complete OFF period between two ON ones, at least) */
  EXPECT_EARLY_READS, /* expect ds18b20_early_reads <n>  (scratchpads read before the end of their conversion, at most) */
  EXPECT_TEMPERATURE, /* expect temperature <n> <min> <max>  (every T<n> the datalog reports, at least one) */
} expect_kind_t;

typedef struct
{
  expect_kind_t kind;
  double t0, t1;
  int pin, node, bit, state;
  double lo, hi;
  int line;
  /* evaluation */
  int done, passed;
  double integral, measured;
} expect_t;

typedef struct
{
  int pin;
  int value;
  double t; /* level from this time on */
} input_t;

typedef struct
{
  double t0, t1;
  int node; /* 0: every node */
} rf_drop_t;

typedef struct
{
  double celsius;
  uint8_t rom[8];
} sensor_t;

typedef struct
{
  int pin;       /* local load: output pin */
  int node, bit; /* remote load: node ID (0 for a local load) and bit of the payload */
  int phase;     /* 0-based */
  double watts;
  int relay; /* the contacts follow the pin at once, with no zero-crossing latching */
  /* pin state, as driven by the firmware */
  int state, prev_state;
  avr_cycle_count_t changed_at;
  /* power stage */
  int conducting;
  /* statistics */
  unsigned switches;
  double on_time, energy_wh, first_on;
  /* shortest complete ON and OFF periods (< 0: none yet), from the last change */
  double last_change, min_on, min_off;
  /* delay from a pin change to the zero crossing where the power stage follows it */
  unsigned transitions, at_positive_zc;
  double latency_sum, latency_max;
} load_t;

static struct
{
  double duration;
  double frequency, vrms;
  double vcal[NO_OF_PHASES], pcal[NO_OF_PHASES];
  load_t loads[MAX_LOADS];
  int no_of_loads;
  point_t points[MAX_POINTS];
  int no_of_points;
  expect_t expects[MAX_EXPECTS];
  int no_of_expects;
  input_t inputs[MAX_INPUTS];
  int no_of_inputs;
  double rf_timeout;                    /* ideal receivers only: the firmware has its own */
  int receiver_pins[MAX_RECEIVER_PINS]; /* receiver firmware: output pin of each payload bit */
  int no_of_receiver_pins;
  rf_drop_t rf_drops[MAX_RF_DROPS]; /* frames lost in these windows */
  int no_of_rf_drops;
  double rf_loss;                /* share of frames lost at random, in % */
  int rf_absent;                 /* the router's RFM69 does not answer */
  double rf_absent_t0;           /* ... from this time */
  double rf_absent_t1;           /* ... to this one */
  int rf_loss_max_run;           /* at most this many frames lost at random in a row, per node; 0: no limit */
  sensor_t sensors[DS18B20_MAX]; /* DS18B20 on the 1-Wire bus */
  int no_of_sensors;
  int sensor_pin;
  char name[PATH_MAX];
} scn = {
  .duration = 60.0,
  .rf_timeout = 0.5,
  .frequency = 50.0,
  .vrms = 230.0,
  .vcal = { 0.8151, 0.8184, 0.8195 },
  .pcal = { 0.05, 0.05, 0.05 },
};

static void die(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "grid_sim: ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
  exit(2);
}

static void parse_scenario(const char *path, int depth)
{
  if (depth > 4)
    die("%s: includes nested too deeply", path);

  FILE *f = fopen(path, "r");
  if (!f)
    die("cannot open scenario '%s'", path);

  char dir[PATH_MAX];
  snprintf(dir, sizeof dir, "%s", path);
  dirname(dir);

  char line[512];
  int lineno = 0;
  while (fgets(line, sizeof line, f))
  {
    ++lineno;
    char *hash = strchr(line, '#');
    if (hash)
      *hash = '\0';

    char cmd[32] = "";
    if (sscanf(line, "%31s", cmd) != 1)
      continue;

    const char *args = strstr(line, cmd) + strlen(cmd);
    int ok = 1;

    if (!strcmp(cmd, "include"))
    {
      char file[256], full[PATH_MAX + 257];
      ok = sscanf(args, "%255s", file) == 1;
      if (ok)
      {
        snprintf(full, sizeof full, "%s/%s", dir, file);
        parse_scenario(full, depth + 1);
      }
    }
    else if (!strcmp(cmd, "duration"))
      ok = sscanf(args, "%lf", &scn.duration) == 1;
    else if (!strcmp(cmd, "mains"))
      ok = sscanf(args, "%lf %lf", &scn.frequency, &scn.vrms) == 2;
    else if (!strcmp(cmd, "vcal"))
      ok = sscanf(args, "%lf %lf %lf", &scn.vcal[0], &scn.vcal[1], &scn.vcal[2]) == 3;
    else if (!strcmp(cmd, "pcal"))
      ok = sscanf(args, "%lf %lf %lf", &scn.pcal[0], &scn.pcal[1], &scn.pcal[2]) == 3;
    else if (!strcmp(cmd, "load") || !strcmp(cmd, "relay"))
    {
      if (scn.no_of_loads == MAX_LOADS)
        die("%s:%d: too many loads", path, lineno);
      load_t *l = &scn.loads[scn.no_of_loads];
      ok = sscanf(args, "%d %d %lf", &l->pin, &l->phase, &l->watts) == 3 && l->pin >= 0 && l->pin <= 13
           && l->phase >= 1 && l->phase <= NO_OF_PHASES;
      l->phase -= 1;
      l->first_on = l->last_change = l->min_on = l->min_off = -1.0;
      l->relay = !strcmp(cmd, "relay");
      if (ok)
        ++scn.no_of_loads;
    }
    else if (!strcmp(cmd, "remote"))
    {
      if (scn.no_of_loads == MAX_LOADS)
        die("%s:%d: too many loads", path, lineno);
      load_t *l = &scn.loads[scn.no_of_loads];
      ok = sscanf(args, "%d %d %d %lf", &l->node, &l->bit, &l->phase, &l->watts) == 4 && l->node >= 1
           && l->node <= 1023 && l->bit >= 0 && l->bit <= 7 && l->phase >= 1 && l->phase <= NO_OF_PHASES;
      l->pin = -1;
      l->phase -= 1;
      l->first_on = l->last_change = l->min_on = l->min_off = -1.0;
      if (ok)
        ++scn.no_of_loads;
    }
    else if (!strcmp(cmd, "rf_timeout"))
      ok = sscanf(args, "%lf", &scn.rf_timeout) == 1 && scn.rf_timeout > 0;
    else if (!strcmp(cmd, "receiver_pins"))
    {
      int pin, n;
      scn.no_of_receiver_pins = 0;
      for (const char *p = args; sscanf(p, "%d%n", &pin, &n) == 1; p += n)
      {
        ok = ok && pin >= 0 && pin <= 13 && scn.no_of_receiver_pins < MAX_RECEIVER_PINS;
        if (ok)
          scn.receiver_pins[scn.no_of_receiver_pins++] = pin;
      }
      ok = ok && scn.no_of_receiver_pins;
    }
    else if (!strcmp(cmd, "rf_drop"))
    {
      if (scn.no_of_rf_drops == MAX_RF_DROPS)
        die("%s:%d: too many rf_drop windows", path, lineno);
      rf_drop_t *d = &scn.rf_drops[scn.no_of_rf_drops];
      d->node = 0;
      ok = sscanf(args, "%lf %lf %d", &d->t0, &d->t1, &d->node) >= 2 && d->t1 > d->t0 && d->node >= 0;
      if (ok)
        ++scn.no_of_rf_drops;
    }
    else if (!strcmp(cmd, "rf_absent"))
    {
      scn.rf_absent = 1;
      scn.rf_absent_t0 = 0;
      scn.rf_absent_t1 = HUGE_VAL;
      ok = sscanf(args, "%lf %lf", &scn.rf_absent_t0, &scn.rf_absent_t1) != 1 && scn.rf_absent_t1 > scn.rf_absent_t0;
    }
    else if (!strcmp(cmd, "rf_loss"))
      ok = sscanf(args, "%lf %d", &scn.rf_loss, &scn.rf_loss_max_run) >= 1 && scn.rf_loss >= 0 && scn.rf_loss <= 100 && scn.rf_loss_max_run >= 0;
    else if (!strcmp(cmd, "input"))
    {
      if (scn.no_of_inputs == MAX_INPUTS)
        die("%s:%d: too many inputs", path, lineno);
      input_t *in = &scn.inputs[scn.no_of_inputs];
      in->t = 0;
      ok = sscanf(args, "%d %d %lf", &in->pin, &in->value, &in->t) >= 2 && in->pin >= 0 && in->pin <= 13 && in->t >= 0;
      if (ok)
        ++scn.no_of_inputs;
    }
    else if (!strcmp(cmd, "ds18b20"))
    {
      /* ds18b20 <pin> <degrees C> <ROM code, 8 bytes in hex>: a sensor on the 1-Wire bus of <pin> */
      if (scn.no_of_sensors == DS18B20_MAX)
        die("%s:%d: too many DS18B20", path, lineno);
      sensor_t *s = &scn.sensors[scn.no_of_sensors];
      unsigned r[8];
      int pin;
      ok = sscanf(args, "%d %lf %x %x %x %x %x %x %x %x", &pin, &s->celsius, &r[0], &r[1], &r[2], &r[3], &r[4], &r[5],
                  &r[6], &r[7])
             == 10
           && pin >= 0 && pin <= 13 && (!scn.no_of_sensors || pin == scn.sensor_pin);
      for (int k = 0; ok && k < 8; ++k)
      {
        ok = r[k] <= 0xff;
        s->rom[k] = (uint8_t)r[k];
      }
      if (ok)
      {
        scn.sensor_pin = pin;
        ++scn.no_of_sensors;
      }
    }
    else if (!strcmp(cmd, "at"))
    {
      if (scn.no_of_points == MAX_POINTS)
        die("%s:%d: too many points", path, lineno);
      point_t *p = &scn.points[scn.no_of_points];
      ok = sscanf(args, "%lf %lf %lf %lf", &p->t, &p->surplus[0], &p->surplus[1], &p->surplus[2]) == 4;
      if (ok && scn.no_of_points && p->t < scn.points[scn.no_of_points - 1].t)
        die("%s:%d: points must be in chronological order", path, lineno);
      if (ok)
        ++scn.no_of_points;
    }
    else if (!strcmp(cmd, "expect"))
    {
      if (scn.no_of_expects == MAX_EXPECTS)
        die("%s:%d: too many expectations", path, lineno);
      expect_t *e = &scn.expects[scn.no_of_expects];
      char a[32], b[32];
      double t;
      e->line = lineno;
      if (sscanf(args, " isr_max %lf", &e->hi) == 1)
        e->kind = EXPECT_ISR_MAX;
      else if (sscanf(args, " min_sample_sets %lf", &e->lo) == 1)
        e->kind = EXPECT_MIN_SETS;
      else if (sscanf(args, " isr_overruns %lf", &e->hi) == 1)
        e->kind = EXPECT_OVERRUNS;
      else if (sscanf(args, " misfiled_samples %lf", &e->hi) == 1)
        e->kind = EXPECT_MISFILED;
      else if (sscanf(args, " admux_delay_min %lf", &e->lo) == 1)
        e->kind = EXPECT_ADMUX;
      else if (sscanf(args, " admux_delay_max %lf", &e->hi) == 1)
        e->kind = EXPECT_ADMUX_MAX;
      else if (sscanf(args, " rf_max_gap %d %lf", &e->node, &e->hi) == 2)
        e->kind = EXPECT_RF_GAP;
      else if (sscanf(args, " rf_links_lost %d %lf %lf", &e->node, &e->lo, &e->hi) == 3 && e->hi >= e->lo)
        e->kind = EXPECT_RF_LOST;
      else if (sscanf(args, " switches %d %lf %lf", &e->pin, &e->lo, &e->hi) == 3 && e->hi >= e->lo)
        e->kind = EXPECT_SWITCHES;
      else if (sscanf(args, " min_on %d %lf", &e->pin, &e->lo) == 2)
        e->kind = EXPECT_MIN_ON;
      else if (sscanf(args, " min_off %d %lf", &e->pin, &e->lo) == 2)
        e->kind = EXPECT_MIN_OFF;
      else if (sscanf(args, " ds18b20_early_reads %lf", &e->hi) == 1)
        e->kind = EXPECT_EARLY_READS;
      else if (sscanf(args, " temperature %d %lf %lf", &e->node, &e->lo, &e->hi) == 3 && e->node >= 1
               && e->node <= MAX_TEMPERATURES && e->hi >= e->lo)
        e->kind = EXPECT_TEMPERATURE;
      else if (sscanf(args, "%lf pin %d %31s", &t, &e->pin, a) == 3 && (!strcmp(a, "on") || !strcmp(a, "off")))
      {
        e->kind = EXPECT_PIN;
        e->t0 = t;
        e->state = !strcmp(a, "on");
      }
      else if (sscanf(args, "%lf remote %d %d %31s", &t, &e->node, &e->bit, a) == 4
               && (!strcmp(a, "on") || !strcmp(a, "off")))
      {
        e->kind = EXPECT_PIN;
        e->pin = -1;
        e->t0 = t;
        e->state = !strcmp(a, "on");
      }
      else if (sscanf(args, "%lf %lf %31s %lf %lf", &e->t0, &e->t1, b, &e->lo, &e->hi) == 5 && !strcmp(b, "grid_avg")
               && e->t1 > e->t0)
        e->kind = EXPECT_GRID_AVG;
      else
        ok = 0;
      if (ok)
        ++scn.no_of_expects;
    }
    else
      die("%s:%d: unknown command '%s'", path, lineno, cmd);

    if (!ok)
      die("%s:%d: invalid '%s' line", path, lineno, cmd);
  }
  fclose(f);
}

/* surplus of one phase at time t: linear interpolation between the points */
static double surplus_at(int phase, double t)
{
  if (!scn.no_of_points)
    return 0.0;
  if (t <= scn.points[0].t)
    return scn.points[0].surplus[phase];
  for (int i = 1; i < scn.no_of_points; ++i)
  {
    const point_t *a = &scn.points[i - 1], *b = &scn.points[i];
    if (t < b->t)
      return (b->t == a->t) ? b->surplus[phase]
                            : a->surplus[phase] + (b->surplus[phase] - a->surplus[phase]) * (t - a->t) / (b->t - a->t);
  }
  return scn.points[scn.no_of_points - 1].surplus[phase];
}

/* ------------------------------------------------------------------------- */
/* simulation state                                                            */

static avr_t *avr;
static int quiet;
static FILE *trace_file, *events_file;

static double now(void)
{
  return (double)avr->cycle / F_CPU;
}

static struct
{
  double last_t;
  long half_cycle[NO_OF_PHASES]; /* index of the current half cycle of each phase */
  double export_w[NO_OF_PHASES]; /* current grid export per phase (< 0 = import) */
  double import_wh, export_wh;
  double phase_import_wh[NO_OF_PHASES], phase_export_wh[NO_OF_PHASES];
} grid;

static struct
{
  avr_cycle_count_t last_trigger;
  uint64_t conversions;
  avr_cycle_count_t min_period, max_period;
  int clipped;
  /* The firmware files the conversions as V1 I1 V2 I2 V3 I3 in turn, and writes
   * ADMUX at the end of its ISR for the conversion after next. When the ISR runs
   * longer than one conversion, that conversion has already started on the old
   * channel: the sample is filed under the wrong channel. */
  int expected_src;
  uint64_t misfiled;
  double first_misfiled;
  /* the reference the firmware selected (REFS1:0 of ADMUX), in mV: 0 before the first conversion */
  double vref_mv;
  int vref_changed;
} adc = { .min_period = UINT64_MAX, .expected_src = -1 };

static struct
{
  avr_cycle_count_t started;
  uint64_t count;
  uint64_t total;
  avr_cycle_count_t max;
  double max_at;
  uint64_t overruns; /* calls longer than one conversion: the next sample may use the wrong channel */
  int running;
} isr;

/* ADMUX writes of the ADC ISR, timed from the start of the conversion in progress.
 * Free-running, a conversion starts when the previous one completes and raises the
 * interrupt. The ATmega328P datasheet (24.5) allows changing ADMUX during a conversion
 * only one ADC clock (128 CPU cycles) or more after it started: earlier, the conversion
 * that just started may already take the new channel. The simulated ADC locks the
 * channel at the very start, so misfiled_samples cannot see such a write: this does. */
static struct
{
  avr_cycle_count_t conversion_started;
  uint64_t writes;
  uint64_t early; /* less than one ADC clock after the conversion started */
  avr_cycle_count_t min, max;
  double min_at;
} admux = { .min = UINT64_MAX };

/* the temperatures of the datalog (", T<n>:<value>"): lines with it, lowest, highest */
typedef struct
{
  int lines;
  double min, max;
} reported_t;

static struct
{
  char line[256];
  size_t len;
  int datalog_lines;
  int min_sets, max_sets;
  reported_t temperature[MAX_TEMPERATURES];
} serial = { .min_sets = INT_MAX, .max_sets = INT_MIN };

static ds18b20_bus_t onewire;

/* a remote unit running the receiver firmware in its own simulated AVR */
typedef struct
{
  int node;
  const char *elf;
  avr_t *avr;
  int state;
  rfm69_t chip;
  char line[256]; /* serial output */
  size_t len;
} receiver_t;

static receiver_t receivers[MAX_RECEIVERS];
static int no_of_receivers;

static struct
{
  rfm69_t chip;
  struct rf_node
  {
    int id;
    unsigned long frames, lost;
    double first, last, max_gap, air_time;
    unsigned links_lost;
    int lost_in_a_row; /* frames lost at random in a row (rf_loss) */
  } nodes[MAX_RF_NODES];
  int no_of_nodes;
  uint32_t random; /* state of the frame loss generator: the same losses on every run */
} rf = { .random = 2463534242U };

static receiver_t *receiver_of(int node)
{
  for (int i = 0; i < no_of_receivers; ++i)
    if (receivers[i].node == node)
      return &receivers[i];
  return NULL;
}

static const char *load_name(const load_t *l)
{
  static char name[16];
  if (l->node)
    snprintf(name, sizeof name, "R%d.%d", l->node, l->bit);
  else
    snprintf(name, sizeof name, "D%d", l->pin);
  return name;
}

/* pin state at a given cycle, from the last change of that pin */
static int load_state_at(const load_t *l, avr_cycle_count_t cycle)
{
  return (l->changed_at <= cycle) ? l->state : l->prev_state;
}

/* advances the power model to the current time */
static void update_grid(void)
{
  const double t = now();
  const double dt = t - grid.last_t;

  /* energy over the elapsed interval, with the conduction states it had */
  if (dt > 0)
  {
    double total_import_w = 0;
    for (int k = 0; k < NO_OF_PHASES; ++k)
    {
      const double import_w = -grid.export_w[k];
      total_import_w += import_w;
      if (import_w > 0)
        grid.phase_import_wh[k] += import_w * dt / 3600.0;
      else
        grid.phase_export_wh[k] -= import_w * dt / 3600.0;
    }
    if (total_import_w > 0)
      grid.import_wh += total_import_w * dt / 3600.0;
    else
      grid.export_wh -= total_import_w * dt / 3600.0;

    for (int i = 0; i < scn.no_of_loads; ++i)
    {
      load_t *l = &scn.loads[i];
      if (l->conducting)
      {
        l->on_time += dt;
        l->energy_wh += l->watts * dt / 3600.0;
      }
    }

    for (int i = 0; i < scn.no_of_expects; ++i)
    {
      expect_t *e = &scn.expects[i];
      if (e->kind != EXPECT_GRID_AVG)
        continue;
      const double a = (grid.last_t > e->t0) ? grid.last_t : e->t0;
      const double b = (t < e->t1) ? t : e->t1;
      if (b > a)
        e->integral += total_import_w * (b - a);
    }
  }
  grid.last_t = t;

  /* zero crossings: phase k is sin(2 pi f t - 2 pi k / 3), so its half cycles
   * are numbered floor(2 f t - 2 k / 3) and start at t = (m + 2 k / 3) / (2 f) */
  for (int k = 0; k < NO_OF_PHASES; ++k)
  {
    const long m = (long)floor(2.0 * scn.frequency * t - 2.0 * k / 3.0);
    if (m == grid.half_cycle[k])
      continue;
    grid.half_cycle[k] = m;

    const double t_zc = (m + 2.0 * k / 3.0) / (2.0 * scn.frequency);
    const avr_cycle_count_t zc_cycle = (avr_cycle_count_t)(t_zc * F_CPU);

    /* a zero-crossing triac driver latches its input at the crossing */
    for (int i = 0; i < scn.no_of_loads; ++i)
    {
      load_t *l = &scn.loads[i];
      if (l->phase != k || l->relay)
        continue;
      const int conducting = load_state_at(l, zc_cycle);
      if (conducting != l->conducting)
      {
        /* m even: the voltage of phase k rises through zero */
        const double latency = t_zc - (double)l->changed_at / F_CPU;
        ++l->transitions;
        l->at_positive_zc += (m % 2) == 0;
        l->latency_sum += latency;
        if (latency > l->latency_max)
          l->latency_max = latency;
      }
      l->conducting = conducting;
    }

    /* one trace line per mains cycle, at L1's positive crossing */
    if (k == 0 && (m % 2) == 0 && trace_file)
    {
      unsigned mask = 0;
      for (int i = 0; i < scn.no_of_loads; ++i)
        mask |= (unsigned)scn.loads[i].conducting << i;
      fprintf(trace_file, "%.4f", t_zc);
      for (int j = 0; j < NO_OF_PHASES; ++j)
        fprintf(trace_file, ",%.1f", surplus_at(j, t_zc));
      for (int j = 0; j < NO_OF_PHASES; ++j)
        fprintf(trace_file, ",%.1f", -grid.export_w[j]);
      fprintf(trace_file, ",%u\n", mask);
    }
  }

  /* grid export of each phase: surplus minus the conducting loads */
  for (int k = 0; k < NO_OF_PHASES; ++k)
    grid.export_w[k] = surplus_at(k, t);
  for (int i = 0; i < scn.no_of_loads; ++i)
    if (scn.loads[i].conducting)
      grid.export_w[scn.loads[i].phase] -= scn.loads[i].watts;
}

/* ------------------------------------------------------------------------- */
/* simavr callbacks                                                            */

/* called by the ADC just before it samples: provide the input voltage */
static void adc_trigger_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  (void)param;

  union
  {
    avr_adc_mux_t mux;
    uint32_t v;
  } e = { .v = value };

  if (adc.conversions++)
  {
    const avr_cycle_count_t period = avr->cycle - adc.last_trigger;
    if (period < adc.min_period)
      adc.min_period = period;
    if (period > adc.max_period)
      adc.max_period = period;
  }
  adc.last_trigger = avr->cycle;

  if (e.mux.kind != ADC_MUX_SINGLE || e.mux.src >= 2 * NO_OF_PHASES)
    return;

  /* the first two rounds fill ADMUX's two-conversion pipeline: follow the
   * firmware's sequence from there on */
  if (adc.conversions <= ADC_SEQUENCE_SETTLING)
    adc.expected_src = e.mux.src;
  else if (e.mux.src != adc.expected_src)
  {
    if (!adc.misfiled++)
      adc.first_misfiled = now();
  }
  adc.expected_src = (adc.expected_src + 1) % (2 * NO_OF_PHASES);

  update_grid();

  /* 3-phase PCB: V1 I1 V2 I2 V3 I3 on ADC0 to ADC5 */
  const int phase = e.mux.src / 2;
  const int is_current = e.mux.src & 1;
  const double angle = 2.0 * M_PI * (scn.frequency * now() - phase / 3.0);

  const double vrms_counts = scn.vrms / scn.vcal[phase];
  double counts;
  if (!is_current)
    counts = M_SQRT2 * vrms_counts * sin(angle);
  else
  {
    /* firmware: P = pcal x Vrms_counts x Irms_counts, positive when exporting */
    const double irms_counts = grid.export_w[phase] / (scn.pcal[phase] * vrms_counts);
    counts = M_SQRT2 * irms_counts * sin(angle);
  }

  if (counts > ADC_MAX_SWING || counts < -ADC_MAX_SWING)
  {
    counts = (counts > 0) ? ADC_MAX_SWING : -ADC_MAX_SWING;
    if (!adc.clipped++)
      fprintf(stderr, "grid_sim: warning: ADC%d clipped at %.3f s\n", e.mux.src, now());
  }

  /* The front end gives the same counts on both boards: the analog levels follow the
   * reference the firmware selected, AVCC (old board) or the internal 1.1 V (new board) */
  const double vref_mv = (avr->data[ADMUX_ADDR] >> 6) == 3 ? INTERNAL_REF_MV : AVCC_MV;
  if (adc.vref_mv && vref_mv != adc.vref_mv)
    adc.vref_changed = 1;
  adc.vref_mv = vref_mv;
  const double millivolts = (ADC_MID_COUNTS + counts + 0.5) * vref_mv / 1023.0;
  avr_raise_irq(avr_io_getirq(avr, AVR_IOCTL_ADC_GETIRQ, e.mux.src), (uint32_t)lround(millivolts));
}

static void isr_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  (void)param;

  isr.running = (int)value;
  if (value)
  {
    isr.started = avr->cycle;
    return;
  }
  const avr_cycle_count_t duration = avr->cycle - isr.started;
  ++isr.count;
  isr.total += duration;
  if (duration > ADC_CYCLES_PER_CONVERSION)
    ++isr.overruns;
  if (duration > isr.max)
  {
    isr.max = duration;
    isr.max_at = now();
  }
}

/* the ADC interrupt is raised: free-running, the next conversion starts now */
static void adc_pending_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  (void)param;
  if (value)
    admux.conversion_started = avr->cycle;
}

static void admux_write(struct avr_t *mcu, avr_io_addr_t addr, uint8_t v, void *param)
{
  (void)param;
  avr_core_watch_write(mcu, addr, v);
  /* setup() writes it too, before the ADC runs: only the ISR's writes count */
  if (!isr.running || !admux.conversion_started)
    return;
  const avr_cycle_count_t delay = mcu->cycle - admux.conversion_started;
  ++admux.writes;
  if (delay < ADC_CLOCK_CYCLES)
    ++admux.early;
  if (delay < admux.min)
  {
    admux.min = delay;
    admux.min_at = now();
  }
  if (delay > admux.max)
    admux.max = delay;
}

/* the input of a load's power stage changes: an output pin, or a remote receiver */
static void set_load_state(load_t *l, int value)
{
  value = !!value;
  if (value == l->state)
    return;

  update_grid();

  l->prev_state = l->state;
  l->state = value;
  l->changed_at = avr->cycle;
  if (l->relay)
    l->conducting = value;

  /* the period that ends here: the OFF one before the first switch-on does not count */
  const double t = now();
  if (l->last_change >= 0)
  {
    double *shortest = value ? &l->min_off : &l->min_on;
    if (*shortest < 0 || t - l->last_change < *shortest)
      *shortest = t - l->last_change;
  }
  l->last_change = t;

  if (value)
  {
    ++l->switches;
    if (l->first_on < 0)
      l->first_on = t;
  }
  if (events_file)
    fprintf(events_file, "%.6f,%s,%s\n", now(), load_name(l), value ? "ON" : "OFF");
}

static void pin_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  set_load_state(param, (int)value);
}

static struct rf_node *rf_node(int id)
{
  for (int i = 0; i < rf.no_of_nodes; ++i)
    if (rf.nodes[i].id == id)
      return &rf.nodes[i];
  if (rf.no_of_nodes == MAX_RF_NODES)
    return NULL;
  struct rf_node *n = &rf.nodes[rf.no_of_nodes++];
  n->id = id;
  return n;
}

/* the receiver has heard nothing for its link timeout: all its loads off */
static avr_cycle_count_t rf_link_lost(avr_t *avr_, avr_cycle_count_t when, void *param)
{
  (void)avr_;
  (void)when;
  struct rf_node *n = param;
  ++n->links_lost;
  update_grid();
  for (int i = 0; i < scn.no_of_loads; ++i)
    if (scn.loads[i].node == n->id)
      set_load_state(&scn.loads[i], 0);
  if (events_file)
    fprintf(events_file, "%.6f,RF%d,LINK LOST\n", now(), n->id);
  return 0;
}

/* whether a frame gets lost: in an rf_drop window, or at random (rf_loss) */
static int rf_frame_lost(const rfm69_frame_t *f)
{
  const double t = (double)f->start / F_CPU;
  for (int i = 0; i < scn.no_of_rf_drops; ++i)
  {
    const rf_drop_t *d = &scn.rf_drops[i];
    if (t >= d->t0 && t < d->t1 && (!d->node || d->node == f->target))
      return 1;
  }
  if (scn.rf_loss <= 0)
    return 0;
  /* xorshift32, drawn for every frame: the same sequence whatever the limit below */
  rf.random ^= rf.random << 13;
  rf.random ^= rf.random >> 17;
  rf.random ^= rf.random << 5;
  int lost = rf.random < (uint32_t)(scn.rf_loss / 100.0 * UINT32_MAX);
  /* a limit on the losses in a row makes the longest gap independent of the firmware's timing,
   * which decides which frames the sequence falls on */
  struct rf_node *n = rf_node(f->target);
  if (n)
  {
    if (lost && scn.rf_loss_max_run && n->lost_in_a_row >= scn.rf_loss_max_run)
      lost = 0;
    n->lost_in_a_row = lost ? n->lost_in_a_row + 1 : 0;
  }
  return lost;
}

/* a frame has been sent: every other radio may receive it; without a receiver
 * firmware, the ideal receiver of its target node applies it */
static void rf_frame(const rfm69_frame_t *f, void *param)
{
  const rfm69_t *sender = param;
  const int lost = rf_frame_lost(f);
  if (events_file)
  {
    fprintf(events_file, "%.6f,RF%d,", (double)f->start / F_CPU, f->target);
    for (int i = 0; i < f->len; ++i)
      fprintf(events_file, "%02X", f->payload[i]);
    fprintf(events_file, "%s\n", lost ? " LOST" : "");
  }

  struct rf_node *n = rf_node(f->target);
  if (!n)
    return;
  const double t = now();
  if (n->frames++)
  {
    if (t - n->last > n->max_gap)
      n->max_gap = t - n->last;
  }
  else
    n->first = t;
  n->last = t;
  n->air_time += (double)(f->end - f->start) / F_CPU;

  if (lost)
  {
    ++n->lost;
    return;
  }
  if (&rf.chip != sender)
    rfm69_receive(&rf.chip, f);
  for (int i = 0; i < no_of_receivers; ++i)
    if (&receivers[i].chip != sender)
      rfm69_receive(&receivers[i].chip, f);

  if (!f->len || receiver_of(f->target))
    return;
  update_grid();
  int drives_loads = 0;
  for (int i = 0; i < scn.no_of_loads; ++i)
    if (scn.loads[i].node == f->target)
    {
      set_load_state(&scn.loads[i], (f->payload[0] >> scn.loads[i].bit) & 1);
      drives_loads = 1;
    }
  if (drives_loads)
  {
    avr_cycle_timer_cancel(avr, rf_link_lost, n);
    avr_cycle_timer_register(avr, (avr_cycle_count_t)(scn.rf_timeout * F_CPU), rf_link_lost, n);
  }
}

static void serial_line(const char *line)
{
  /* ", T<n>:<value>" (TEMP_SENSOR_PRESENT), for each valid temperature */
  for (const char *t = strstr(line, ", T"); t; t = strstr(t + 3, ", T"))
  {
    int n;
    double c;
    if (sscanf(t, ", T%d:%lf", &n, &c) == 2 && n >= 1 && n <= MAX_TEMPERATURES)
    {
      reported_t *st = &serial.temperature[n - 1];
      if (!st->lines || c < st->min)
        st->min = c;
      if (!st->lines || c > st->max)
        st->max = c;
      ++st->lines;
    }
  }

  const char *p = strstr(line, "minSampleSets/MC ");
  if (p)
  {
    const int sets = atoi(p + strlen("minSampleSets/MC "));
    ++serial.datalog_lines;
    if (sets < serial.min_sets)
      serial.min_sets = sets;
    if (sets > serial.max_sets)
      serial.max_sets = sets;
  }
  if (!quiet)
    printf("[%8.3f s] %s\n", now(), line);
}

static void uart_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  (void)param;
  const char c = (char)value;
  if (c == '\r')
    return;
  if (c == '\n' || serial.len == sizeof serial.line - 1)
  {
    serial.line[serial.len] = '\0';
    serial_line(serial.line);
    serial.len = 0;
    if (c == '\n')
      return;
  }
  serial.line[serial.len++] = c;
}

/* a line printed by a receiver firmware: shown, and its link losses counted */
static void receiver_line(receiver_t *rx)
{
  if (strstr(rx->line, "RF link LOST"))
  {
    struct rf_node *n = rf_node(rx->node);
    if (n)
      ++n->links_lost;
    if (events_file)
      fprintf(events_file, "%.6f,RF%d,LINK LOST\n", now(), rx->node);
  }
  else if (strstr(rx->line, "RF link restored") && events_file)
    fprintf(events_file, "%.6f,RF%d,LINK RESTORED\n", now(), rx->node);
  if (!quiet)
    printf("[%8.3f s] R%d| %s\n", now(), rx->node, rx->line);
}

static void receiver_uart_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
  (void)irq;
  receiver_t *rx = param;
  const char c = (char)value;
  if (c == '\r')
    return;
  if (c == '\n' || rx->len == sizeof rx->line - 1)
  {
    rx->line[rx->len] = '\0';
    receiver_line(rx);
    rx->len = 0;
    if (c == '\n')
      return;
  }
  rx->line[rx->len++] = c;
}

/* ------------------------------------------------------------------------- */

static char port_of(int pin)
{
  return (pin < 8) ? 'D' : 'B';
}

static int bit_of(int pin)
{
  return (pin < 8) ? pin : pin - 8;
}

/* the levels the input pins read (PORTD, PORTB), and the pins the DS18B20 hold low */
static uint8_t ext[2] = { 0xff, 0xff }, ext_held_low[2];

static void set_external(void)
{
  avr_ioport_external_t ext_d = { .name = 'D', .mask = 0xff, .value = ext[0] & ~ext_held_low[0] };
  avr_ioport_external_t ext_b = { .name = 'B', .mask = 0xff, .value = ext[1] & ~ext_held_low[1] };
  avr_ioctl(avr, AVR_IOCTL_IOPORT_SET_EXTERNAL('D'), &ext_d);
  avr_ioctl(avr, AVR_IOCTL_IOPORT_SET_EXTERNAL('B'), &ext_b);
}

/* the DS18B20 pull their bus low, or release it: the level of the pin as an input, at once */
static void onewire_level(int low, void *param)
{
  (void)param;
  const int pin = scn.sensor_pin;
  uint8_t *held = &ext_held_low[port_of(pin) == 'B'];
  const uint8_t mask = (uint8_t)(1U << bit_of(pin));
  *held = low ? (*held | mask) : (*held & ~mask);
  set_external();
  const uint8_t level = ext[port_of(pin) == 'B'] & ~*held & mask;
  avr_raise_irq(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ(port_of(pin)), bit_of(pin)), level ? 1 : 0);
}

/* Drives the input pins with their levels at time t: unconnected inputs read HIGH, like the
 * firmware's pull-ups; for each pin, the latest 'input' line at or before t wins.
 * simavr copies the external levels into PINx only when the firmware writes the port, so the
 * pin of each 'input' line also gets its level at once, as on the chip (see onewire_level).
 * Returns when the next level change is due. */
static double apply_inputs(double t)
{
  ext[0] = ext[1] = 0xff;
  double since[14];
  double next = INFINITY;

  for (int pin = 0; pin < 14; ++pin)
    since[pin] = -1;
  for (int i = 0; i < scn.no_of_inputs; ++i)
  {
    const input_t *in = &scn.inputs[i];
    if (in->t > t)
    {
      if (in->t < next)
        next = in->t;
      continue;
    }
    if (in->t < since[in->pin])
      continue;
    since[in->pin] = in->t;
    uint8_t *e = &ext[port_of(in->pin) == 'B'];
    const uint8_t mask = (uint8_t)(1U << bit_of(in->pin));
    *e = in->value ? (*e | mask) : (*e & ~mask);
  }
  set_external();
  for (int pin = 0; pin < 14; ++pin)
  {
    if (since[pin] < 0)
      continue;
    const int b = port_of(pin) == 'B';
    const int level = ((ext[b] & ~ext_held_low[b]) >> bit_of(pin)) & 1;
    avr_raise_irq(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ(port_of(pin)), bit_of(pin)), level);
  }
  return next;
}

static void check_timed_expects(void)
{
  const double t = now();
  for (int i = 0; i < scn.no_of_expects; ++i)
  {
    expect_t *e = &scn.expects[i];
    if (e->done || e->kind != EXPECT_PIN || t < e->t0)
      continue;
    e->done = 1;
    int state = -1;
    for (int j = 0; j < scn.no_of_loads; ++j)
    {
      const load_t *l = &scn.loads[j];
      if (e->pin >= 0 ? l->pin == e->pin : (l->node == e->node && l->bit == e->bit))
        state = l->state;
    }
    e->measured = state;
    e->passed = (state == e->state);
  }
}

static int report_expects(void)
{
  int failed = 0;
  if (!scn.no_of_expects)
    return 0;

  printf("\nExpectations\n");
  for (int i = 0; i < scn.no_of_expects; ++i)
  {
    expect_t *e = &scn.expects[i];
    char what[128];
    switch (e->kind)
    {
      case EXPECT_PIN:
        if (e->pin >= 0)
          snprintf(what, sizeof what, "at %.1f s, D%d %s", e->t0, e->pin, e->state ? "ON" : "OFF");
        else
          snprintf(what, sizeof what, "at %.1f s, R%d.%d %s", e->t0, e->node, e->bit, e->state ? "ON" : "OFF");
        if (!e->done)
          e->passed = 0, snprintf(what + strlen(what), sizeof what - strlen(what), "  (not reached)");
        break;
      case EXPECT_GRID_AVG:
        e->done = e->t1 <= now();
        e->measured = e->integral / (e->t1 - e->t0);
        e->passed = e->done && e->measured >= e->lo && e->measured <= e->hi;
        snprintf(what, sizeof what, "%.1f-%.1f s, grid average in [%.0f, %.0f] W: %.1f W", e->t0, e->t1, e->lo, e->hi,
                 e->measured);
        break;
      case EXPECT_ISR_MAX:
        e->passed = isr.count && isr.max <= e->hi;
        snprintf(what, sizeof what, "ADC ISR at most %.0f cycles: %llu", e->hi, (unsigned long long)isr.max);
        break;
      case EXPECT_OVERRUNS:
        e->passed = isr.count && isr.overruns <= e->hi;
        snprintf(what, sizeof what, "ADC ISR overruns at most %.0f: %llu", e->hi, (unsigned long long)isr.overruns);
        break;
      case EXPECT_MISFILED:
        e->passed = adc.conversions > ADC_SEQUENCE_SETTLING && adc.misfiled <= e->hi;
        snprintf(what, sizeof what, "samples filed under the wrong channel at most %.0f: %llu", e->hi,
                 (unsigned long long)adc.misfiled);
        break;
      case EXPECT_ADMUX:
        e->passed = admux.writes && admux.min >= e->lo;
        snprintf(what, sizeof what, "ADMUX written at least %.0f cycles after its conversion started: %llu", e->lo,
                 admux.writes ? (unsigned long long)admux.min : 0ULL);
        break;
      case EXPECT_ADMUX_MAX:
        e->passed = admux.writes && admux.max <= e->hi;
        snprintf(what, sizeof what, "ADMUX written at most %.0f cycles after its conversion started: %llu", e->hi,
                 admux.writes ? (unsigned long long)admux.max : 0ULL);
        break;
      case EXPECT_RF_GAP:
        {
          const struct rf_node *n = NULL;
          for (int j = 0; j < rf.no_of_nodes; ++j)
            if (rf.nodes[j].id == e->node)
              n = &rf.nodes[j];
          /* the silence since the last frame counts too */
          e->measured = n ? fmax(n->max_gap, now() - n->last) : -1;
          e->passed = n && e->measured <= e->hi;
          snprintf(what, sizeof what, "RF frames to node %d at most %.3f s apart: %.3f s", e->node, e->hi, e->measured);
          break;
        }
      case EXPECT_RF_LOST:
        {
          e->measured = 0;
          for (int j = 0; j < rf.no_of_nodes; ++j)
            if (rf.nodes[j].id == e->node)
              e->measured = rf.nodes[j].links_lost;
          e->passed = e->measured >= e->lo && e->measured <= e->hi;
          snprintf(what, sizeof what, "node %d lost the RF link %.0f to %.0f times: %.0f", e->node, e->lo, e->hi,
                   e->measured);
          break;
        }
      case EXPECT_SWITCHES:
      case EXPECT_MIN_ON:
      case EXPECT_MIN_OFF:
        {
          const load_t *l = NULL;
          for (int j = 0; j < scn.no_of_loads; ++j)
            if (scn.loads[j].pin == e->pin)
              l = &scn.loads[j];
          if (e->kind == EXPECT_SWITCHES)
          {
            e->measured = l ? (double)l->switches : -1.0;
            e->passed = l && e->measured >= e->lo && e->measured <= e->hi;
            snprintf(what, sizeof what, "D%d switched on %.0f to %.0f times: %.0f", e->pin, e->lo, e->hi, e->measured);
          }
          else
          {
            /* no complete period: nothing to contradict the minimum */
            const int on = e->kind == EXPECT_MIN_ON;
            e->measured = l ? (on ? l->min_on : l->min_off) : -1;
            e->passed = l && (e->measured < 0 || e->measured >= e->lo);
            if (l && e->measured < 0)
              snprintf(what, sizeof what, "D%d %s at least %g s: no complete period", e->pin, on ? "ON" : "OFF", e->lo);
            else
              snprintf(what, sizeof what, "D%d %s at least %g s: %.3f s", e->pin, on ? "ON" : "OFF", e->lo,
                       e->measured);
          }
          break;
        }
      case EXPECT_EARLY_READS:
        {
          unsigned early = 0;
          for (int j = 0; j < onewire.no_of_devs; ++j)
            early += onewire.dev[j].early_reads;
          e->measured = early;
          e->passed = onewire.no_of_devs && e->measured <= e->hi;
          snprintf(what, sizeof what, "DS18B20 scratchpads read before the end of their conversion at most %.0f: %.0f",
                   e->hi, e->measured);
          break;
        }
      case EXPECT_TEMPERATURE:
        {
          const reported_t *st = &serial.temperature[e->node - 1];
          e->passed = st->lines && st->min >= e->lo && st->max <= e->hi;
          if (st->lines)
            snprintf(what, sizeof what, "T%d reported in [%g, %g]: %.2f to %.2f, in %d of %d datalog lines", e->node,
                     e->lo, e->hi, st->min, st->max, st->lines, serial.datalog_lines);
          else
            snprintf(what, sizeof what, "T%d reported in [%g, %g]: never reported", e->node, e->lo, e->hi);
          break;
        }
      case EXPECT_MIN_SETS:
        e->passed = serial.datalog_lines && serial.min_sets >= e->lo;
        snprintf(what, sizeof what, "min sample sets per mains cycle at least %.0f: %d", e->lo,
                 serial.datalog_lines ? serial.min_sets : -1);
        break;
    }
    printf("  %s  line %3d: %s\n", e->passed ? "PASS" : "FAIL", e->line, what);
    failed += !e->passed;
  }
  printf("  %d/%d passed\n", scn.no_of_expects - failed, scn.no_of_expects);
  return failed;
}

static void usage(void)
{
  fprintf(stderr, "usage: grid_sim [-q] [-t trace.csv] [-e events.csv] [-r node=receiver.elf]... [-b board.scn] firmware.elf "
                  "scenario.scn\n");
  exit(2);
}

/* a simulated ATmega328P running the given firmware, its serial output sent to uart_cb */
static avr_t *make_avr(const char *elf_path, avr_irq_notify_t uart_cb, void *uart_param)
{
  elf_firmware_t fw = { 0 };
  if (elf_read_firmware(elf_path, &fw))
    die("cannot read firmware '%s'", elf_path);
  fw.frequency = F_CPU;
  fw.vcc = fw.avcc = fw.aref = 5000;

  avr_t *mcu = avr_make_mcu_by_name("atmega328p");
  if (!mcu)
    die("atmega328p not supported by this simavr");
  avr_init(mcu);
  mcu->log = LOG_WARNING;
  avr_load_firmware(mcu, &fw);

  /* serial output: captured here instead of simavr's console dump */
  uint32_t flags = 0;
  avr_ioctl(mcu, AVR_IOCTL_UART_GET_FLAGS('0'), &flags);
  flags &= ~AVR_UART_FLAG_STDIO;
  avr_ioctl(mcu, AVR_IOCTL_UART_SET_FLAGS('0'), &flags);
  avr_irq_register_notify(avr_io_getirq(mcu, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_OUTPUT), uart_cb, uart_param);
  return mcu;
}

int main(int argc, char *argv[])
{
  const char *trace_path = NULL, *events_path = NULL, *board_path = NULL;
  int argi = 1;
  for (; argi < argc && argv[argi][0] == '-'; ++argi)
  {
    if (!strcmp(argv[argi], "-q"))
      quiet = 1;
    else if (!strcmp(argv[argi], "-t") && argi + 1 < argc)
      trace_path = argv[++argi];
    else if (!strcmp(argv[argi], "-e") && argi + 1 < argc)
      events_path = argv[++argi];
    else if (!strcmp(argv[argi], "-b") && argi + 1 < argc)
      board_path = argv[++argi];
    else if (!strcmp(argv[argi], "-r") && argi + 1 < argc)
    {
      receiver_t *rx = &receivers[no_of_receivers];
      const char *spec = argv[++argi], *eq = strchr(spec, '=');
      if (no_of_receivers == MAX_RECEIVERS || !eq || (rx->node = atoi(spec)) < 1 || receiver_of(rx->node))
        usage();
      rx->elf = eq + 1;
      ++no_of_receivers;
    }
    else
      usage();
  }
  if (argc - argi != 2)
    usage();

  const char *elf_path = argv[argi];
  snprintf(scn.name, sizeof scn.name, "%s", argv[argi + 1]);
  parse_scenario(scn.name, 0);
  /* read last: the board's settings (vcal, pcal) replace those of the scenario */
  if (board_path)
    parse_scenario(board_path, 0);

  avr = make_avr(elf_path, uart_hook, NULL);

  avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_ADC_GETIRQ, ADC_IRQ_OUT_TRIGGER), adc_trigger_hook, NULL);
  avr_irq_register_notify(avr_get_interrupt_irq(avr, ADC_VECTOR) + AVR_INT_IRQ_RUNNING, isr_hook, NULL);
  avr_irq_register_notify(avr_get_interrupt_irq(avr, ADC_VECTOR) + AVR_INT_IRQ_PENDING, adc_pending_hook, NULL);
  avr_register_io_write(avr, ADMUX_ADDR, admux_write, NULL);

  double next_input_t = apply_inputs(0);

  for (int i = 0; i < scn.no_of_loads; ++i)
  {
    load_t *l = &scn.loads[i];
    if (!l->node)
      avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ(port_of(l->pin)), bit_of(l->pin)), pin_hook,
                              l);
  }
  rfm69_init(&rf.chip, avr, RF_CS_PORT, RF_CS_BIT, rf_frame, &rf.chip);
  rf.chip.absent = scn.rf_absent && scn.rf_absent_t0 <= 0;

  if (scn.no_of_sensors)
  {
    ds18b20_init(&onewire, avr, port_of(scn.sensor_pin), bit_of(scn.sensor_pin), scn.frequency, onewire_level, NULL);
    for (int i = 0; i < scn.no_of_sensors; ++i)
      ds18b20_add(&onewire, scn.sensors[i].celsius, scn.sensors[i].rom);
  }

  /* remote units running the receiver firmware: its load pins drive their remote loads */
  for (int r = 0; r < no_of_receivers; ++r)
  {
    receiver_t *rx = &receivers[r];
    rx->avr = make_avr(rx->elf, receiver_uart_hook, rx);
    rx->state = cpu_Running;
    rfm69_init(&rx->chip, rx->avr, RF_CS_PORT, RF_CS_BIT, rf_frame, &rx->chip);
    rfm69_connect_dio0(&rx->chip, RF_IRQ_PORT, RF_IRQ_BIT);
    for (int i = 0; i < scn.no_of_loads; ++i)
    {
      load_t *l = &scn.loads[i];
      if (l->node != rx->node)
        continue;
      if (l->bit >= scn.no_of_receiver_pins)
        die("remote load %s: no receiver pin for bit %d (receiver_pins)", load_name(l), l->bit);
      const int pin = scn.receiver_pins[l->bit];
      avr_irq_register_notify(avr_io_getirq(rx->avr, AVR_IOCTL_IOPORT_GETIRQ(port_of(pin)), bit_of(pin)), pin_hook,
                              l);
    }
  }

  if (trace_path)
  {
    if (!(trace_file = fopen(trace_path, "w")))
      die("cannot write '%s'", trace_path);
    fprintf(trace_file, "t,surplus1,surplus2,surplus3,grid1,grid2,grid3,loads\n");
  }
  if (events_path)
  {
    if (!(events_file = fopen(events_path, "w")))
      die("cannot write '%s'", events_path);
    fprintf(events_file, "t,pin,state\n");
  }
  for (int k = 0; k < NO_OF_PHASES; ++k)
    grid.half_cycle[k] = LONG_MIN;

  const avr_cycle_count_t end = (avr_cycle_count_t)(scn.duration * F_CPU);
  int state = cpu_Running;
  while (avr->cycle < end)
  {
    state = avr_run(avr);
    if (state == cpu_Done || state == cpu_Crashed)
      break;
    /* the receivers run in step with the router, same clock */
    for (int r = 0; r < no_of_receivers; ++r)
    {
      receiver_t *rx = &receivers[r];
      while (rx->avr->cycle < avr->cycle && rx->state != cpu_Done && rx->state != cpu_Crashed)
        rx->state = avr_run(rx->avr);
    }
    check_timed_expects();
    if (now() >= next_input_t)
      next_input_t = apply_inputs(now());
    if (scn.rf_absent)
      rf.chip.absent = now() >= scn.rf_absent_t0 && now() < scn.rf_absent_t1;
  }
  update_grid();

  /* ----------------------------------------------------------------------- */
  printf("\n== grid_sim: %s, %.1f s simulated\n", scn.name, now());
  if (state == cpu_Crashed)
    printf("  FIRMWARE CRASHED at %.3f s\n", now());

  printf("ADC       conversion period %llu-%llu cycles (expected %d), %llu conversions%s\n",
         (unsigned long long)adc.min_period, (unsigned long long)adc.max_period, ADC_CYCLES_PER_CONVERSION,
         (unsigned long long)adc.conversions, adc.clipped ? ", CLIPPED" : "");
  printf("ADC       reference %s%s\n",
         adc.vref_mv == INTERNAL_REF_MV ? "internal 1.1 V (new board)" : adc.vref_mv ? "AVCC 5 V (old board)"
                                                                                     : "unknown",
         adc.vref_changed ? ", CHANGED while running" : "");
  printf("ADC       %llu samples filed under the wrong channel", (unsigned long long)adc.misfiled);
  if (adc.misfiled)
    printf(", first at %.3f s", adc.first_misfiled);
  printf("\n");
  if (admux.writes)
    printf("ADC       ADMUX written %llu-%llu cycles after its conversion started (at least %d), min at %.3f s%s\n",
           (unsigned long long)admux.min, (unsigned long long)admux.max, ADC_CLOCK_CYCLES, admux.min_at,
           admux.early ? ", TOO EARLY" : "");
  if (isr.count)
    printf("ADC ISR   average %.1f cycles, max %llu cycles (%.1f us) at %.3f s, %llu of %llu calls over %d cycles\n",
           (double)isr.total / isr.count, (unsigned long long)isr.max, isr.max * 1e6 / F_CPU, isr.max_at,
           (unsigned long long)isr.overruns, (unsigned long long)isr.count, ADC_CYCLES_PER_CONVERSION);
  if (serial.datalog_lines)
    printf("Datalog   %d lines, min sample sets per mains cycle %d-%d\n", serial.datalog_lines, serial.min_sets,
           serial.max_sets);
  for (int n = 0; n < MAX_TEMPERATURES; ++n)
    if (serial.temperature[n].lines)
      printf("Datalog   T%d in %d lines, %.2f to %.2f C\n", n + 1, serial.temperature[n].lines, serial.temperature[n].min,
             serial.temperature[n].max);
  ds18b20_report(&onewire);
  for (int i = 0; i < scn.no_of_loads; ++i)
  {
    const load_t *l = &scn.loads[i];
    printf("%s %-5s L%d %5.0f W: %4u switch-ons, on %5.1f %%, %7.2f Wh, first on at %s", l->relay ? "Relay" : "Load ",
           load_name(l), l->phase + 1, l->watts, l->switches, 100.0 * l->on_time / now(), l->energy_wh,
           l->first_on < 0 ? "never" : "");
    if (l->first_on >= 0)
      printf("%.3f s", l->first_on);
    printf("\n");
    if (l->relay && (l->min_on >= 0 || l->min_off >= 0))
      printf("          shortest ON %.1f s, shortest OFF %.1f s (complete periods; -1: none)\n", l->min_on, l->min_off);
    if (l->transitions)
      printf("          switching latency average %.2f ms, max %.2f ms, %u of %u at a rising zero crossing\n",
             1e3 * l->latency_sum / l->transitions, 1e3 * l->latency_max, l->at_positive_zc, l->transitions);
  }
  for (int i = 0; i < rf.no_of_nodes; ++i)
  {
    const struct rf_node *n = &rf.nodes[i];
    printf("RF        node %d: %lu frames from %.3f s, at most %.3f s apart, %.2f ms on air each", n->id, n->frames,
           n->first, n->max_gap, 1e3 * n->air_time / n->frames);
    if (n->lost)
      printf(", %lu lost", n->lost);
    if (n->links_lost)
      printf(", link lost %u times", n->links_lost);
    printf("\n");
  }
  if (rf.chip.bad_frames)
    printf("RF        %lu malformed or aborted frames\n", rf.chip.bad_frames);
  for (int r = 0; r < no_of_receivers; ++r)
  {
    const receiver_t *rx = &receivers[r];
    printf("Receiver  node %d (%s): %lu frames received, %lu missed while not listening%s\n", rx->node, rx->elf,
           rx->chip.rx_frames, rx->chip.rx_missed,
           rx->state == cpu_Crashed ? ", CRASHED" : (rx->state == cpu_Done ? ", STOPPED" : ""));
    if (rx->state == cpu_Crashed || rx->state == cpu_Done)
      state = cpu_Crashed;
  }
  printf("Grid      import %.2f Wh, export %.2f Wh (L1 %.2f/%.2f, L2 %.2f/%.2f, L3 %.2f/%.2f)\n", grid.import_wh,
         grid.export_wh, grid.phase_import_wh[0], grid.phase_export_wh[0], grid.phase_import_wh[1],
         grid.phase_export_wh[1], grid.phase_import_wh[2], grid.phase_export_wh[2]);

  int failed = report_expects();

  /* guard against a simavr whose ADC runs at the wrong speed (see avr_adc.c) */
  if (adc.conversions > 1
      && (adc.min_period < ADC_CYCLES_PER_CONVERSION || adc.max_period > ADC_CYCLES_PER_CONVERSION + 16))
  {
    printf("\nERROR: ADC conversion period %llu-%llu cycles instead of %d - is the vendored avr_adc.o linked?\n",
           (unsigned long long)adc.min_period, (unsigned long long)adc.max_period, ADC_CYCLES_PER_CONVERSION);
    ++failed;
  }

  if (trace_file)
    fclose(trace_file);
  if (events_file)
    fclose(events_file);

  return (state == cpu_Crashed || failed) ? 1 : 0;
}
