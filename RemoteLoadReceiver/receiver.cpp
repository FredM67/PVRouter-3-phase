/**
 * @file receiver.cpp
 * @brief Implementation of Remote Load Receiver functions
 * @version 2.0
 * @date 2026-12-11
 * @author Frédéric Metrich (frederic.metrich@live.fr)
 *
 * @copyright Copyright (c) 2025-2026
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <avr/wdt.h>

#include "config.h"
#include "utils_pins.h"  // Fast direct port manipulation

// Global state variables
RfStatus rfStatus{ RfStatus::LOST };
unsigned long lastMessageTime{ 0 };
unsigned long lastRedLedToggle{ 0 };
unsigned long lastGreenLedToggle{ 0 };

constexpr uint16_t buildLoadPinMask()
{
  uint16_t mask{ 0 };
  for (const auto pin : loadPins)
  {
    mask |= bit(pin);
  }
  return mask;
}

inline constexpr uint16_t loadPinMask{ buildLoadPinMask() };

/**
 * @brief Stops the watchdog first thing at boot
 * @details After a watchdog reset, the watchdog stays enabled with its shortest timeout (15 ms):
 *          without a bootloader that clears it (Optiboot does), the board would reset forever.
 */
void disableWatchdogAtBoot() __attribute__((naked, used, section(".init3")));
void disableWatchdogAtBoot()
{
  MCUSR = 0;
  wdt_disable();
}

/**
 * @brief The RFM69 pins, as the remote unit PCB wires them
 * @details Not a setting: the traces fix them. A config_rf.h written before they moved here
 *          still defines them: the build stops on a redefinition, delete the two lines from
 *          your config_rf.h.
 */
namespace RFConfig
{
inline constexpr uint8_t RF_CS_PIN{ 10 }; /**< SPI Chip Select, D10 (moved from config_rf.h: delete it there) */
inline constexpr uint8_t RF_IRQ_PIN{ 2 }; /**< Interrupt, D2 = INT0 (moved from config_rf.h: delete it there) */
}

static_assert(RFConfig::RF_IRQ_PIN == 2, "******** The remote unit PCB wires RF_IRQ_PIN to D2 ! Please check receiver.cpp ! ********");
static_assert(RFConfig::RF_CS_PIN == 10, "******** The remote unit PCB wires RF_CS_PIN to D10 ! Please check receiver.cpp ! ********");

/** @brief The pins the RFM69 uses: its IRQ and chip select, and the SPI bus (D11 to D13) */
inline constexpr uint16_t rfPinMask{ bit(RFConfig::RF_IRQ_PIN) | bit(RFConfig::RF_CS_PIN) | bit(11) | bit(12) | bit(13) };

static_assert((loadPinMask & rfPinMask) == 0, "******** A load pin is wired to the RFM69 (D2, D10 to D13) ! Please check loadPins in your config.h ! ********");
static_assert(!STATUS_LEDS_PRESENT || ((bit(GREEN_LED_PIN) | bit(RED_LED_PIN)) & rfPinMask) == 0, "******** A status LED pin is wired to the RFM69 (D2, D10 to D13) ! Please check your config.h ! ********");

/**
 * @brief true if every output (loads, and the status LEDs when present) is on D0 to D13
 * @details The remote unit uses the router PCB: A0 to A5 (D14 to D19) are its analog inputs.
 *          The pin masks (setPinsAsOutput(), setPinsState()) only cover D0 to D13 anyway.
 */
constexpr bool outputPinsDigital()
{
  for (const auto pin : loadPins)
  {
    if (pin > 13) return false;
  }
  return !STATUS_LEDS_PRESENT || (GREEN_LED_PIN <= 13 && RED_LED_PIN <= 13);
}

/**
 * @brief true if no two outputs (loads, and the status LEDs when present) share a pin
 */
constexpr bool outputPinsDistinct()
{
  uint32_t used{ 0 };
  const uint8_t leds[]{ GREEN_LED_PIN, RED_LED_PIN };
  for (const auto pin : loadPins)
  {
    if (pin < 32 && (used & (1UL << pin))) return false;
    used |= pin < 32 ? 1UL << pin : 0;
  }
  if (STATUS_LEDS_PRESENT)
  {
    for (const auto pin : leds)
    {
      if (pin < 32 && (used & (1UL << pin))) return false;
      used |= pin < 32 ? 1UL << pin : 0;
    }
  }
  return true;
}

static_assert(outputPinsDigital(), "******** A0 to A5 (D14 to D19) are the analog inputs of the PCB: no load or status LED there (D3 to D9 only) ! Please check your config.h ! ********");

static_assert((loadPinMask & (bit(0) | bit(1))) == 0, "******** D0 and D1 are the serial port: no load there ! Please check loadPins in your config.h ! ********");
static_assert(!STATUS_LEDS_PRESENT || ((bit(GREEN_LED_PIN) | bit(RED_LED_PIN)) & (bit(0) | bit(1))) == 0, "******** D0 and D1 are the serial port: no status LED there ! Please check your config.h ! ********");
static_assert(outputPinsDistinct(), "******** Two outputs (loads, status LEDs) share a pin ! Please check your config.h ! ********");

// RFM69 radio instance
RFM69 radio(RFConfig::RF_CS_PIN, RFConfig::RF_IRQ_PIN, RFConfig::IS_RFM69HW);

void initializeReceiver()
{
  // Configure load pins as outputs and set to OFF (fast direct port manipulation)
  setPinsAsOutput< loadPinMask >();
  setPinsState< loadPinMask >(0, loadPinMask);

  // Configure status LEDs if present
  if constexpr (STATUS_LEDS_PRESENT)
  {
    constexpr uint16_t ledPinMask = bit(GREEN_LED_PIN) | bit(RED_LED_PIN);
    setPinsAsOutput< ledPinMask >();
    setPinsState< ledPinMask >(0, ledPinMask);
  }

  // Initialize serial for debugging
  Serial.begin(9600);
  Serial.println();
  Serial.println(F("======================================="));
  Serial.println(F("Remote Load Receiver v2.0 (RFM69)"));
  Serial.println(F("Based on remoteUnit_fasterControl_1"));
  Serial.println(F("======================================="));
  Serial.print(F("Listening to Router ID: "));
  Serial.println(RFConfig::ROUTER_NODE_ID);
  Serial.print(F("My Node ID: "));
  Serial.println(RFConfig::REMOTE_NODE_ID);
  Serial.print(F("Network ID: "));
  Serial.println(RFConfig::NETWORK_ID);
  Serial.print(F("Number of loads: "));
  Serial.println(NO_OF_LOADS);
  Serial.println(F("---------------------------------------"));

  // Resets the board, loads OFF, if loop() stops running
  wdt_enable(WDTO_1S);

  // Initialize RF module
  if (!radio.initialize(RFConfig::FREQUENCY, RFConfig::REMOTE_NODE_ID, RFConfig::NETWORK_ID))
  {
    Serial.println(F("RFM69 initialization FAILED! Retrying after a reset..."));
    while (true)
    {
      // wait for the watchdog reset
    }
  }

  // Optional: set high power mode for RFM69HW
  if constexpr (RFConfig::IS_RFM69HW)
  {
    radio.setHighPower();
  }

  // Optional: enable encryption (must match transmitter)
  // radio.encrypt("sampleEncryptKey");

  Serial.println(F("RF module initialized"));
  Serial.println(F("Waiting for commands..."));
  Serial.println();

  lastMessageTime = millis();
}

void updateLoads(uint8_t bitmask)
{
  uint8_t i{ NO_OF_LOADS };
  do
  {
    --i;
    setPinState(loadPins[i], bitmask & (1 << i));
  } while (i);
}

void updateStatusLED()
{
  if constexpr (!STATUS_LEDS_PRESENT)
  {
    return;
  }

  // Toggled from loop(), not from a timer ISR: it stops blinking if the loop hangs
  if ((millis() - lastGreenLedToggle) >= GREEN_LED_INTERVAL_MS)
  {
    togglePin(GREEN_LED_PIN);
    lastGreenLedToggle += GREEN_LED_INTERVAL_MS;
  }

  if (rfStatus != RfStatus::LOST)
  {
    setPinOFF(RED_LED_PIN);
    return;
  }

  if ((millis() - lastRedLedToggle) <= RED_LED_INTERVAL_MS)
  {
    return;
  }

  togglePin(RED_LED_PIN);
  lastRedLedToggle = millis();
}

void processRfMessages()
{
  // Check for incoming RF data
  if (!radio.receiveDone())
  {
    return;
  }

  // Only process well-formed messages from the expected transmitter
  if (radio.SENDERID != RFConfig::ROUTER_NODE_ID || radio.DATALEN != sizeof(RemoteLoadPayload))
  {
    return;
  }

  // No ACK: the transmitter sends with requestACK=false, so it never blocks waiting for one
  updateLoads(radio.DATA[0]);

  // Update RF status
  lastMessageTime = millis();

  if (rfStatus != RfStatus::OK)
  {
    rfStatus = RfStatus::OK;
    Serial.println(F("RF link restored"));
  }
}

void checkRfTimeout()
{
  // Check for RF timeout
  if ((millis() - lastMessageTime) <= RF_TIMEOUT_MS)
  {
    return;
  }

  if (rfStatus == RfStatus::LOST)
  {
    return;
  }

  rfStatus = RfStatus::LOST;
  Serial.println(F("RF link LOST - turning all loads OFF"));

  // Safety: Turn all loads OFF when RF link is lost
  updateLoads(0);
}

/**
 * @brief Called once during startup.
 */
void setup()
{
  initializeReceiver();
}

/**
 * @brief Main processor loop.
 */
void loop()
{
  wdt_reset();
  processRfMessages();
  checkRfTimeout();
  updateStatusLED();
}
