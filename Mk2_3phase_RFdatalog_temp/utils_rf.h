/**
 * @file utils_rf.h
 * @author Frédéric Metrich (frederic.metrich@live.fr)
 * @brief RF module support for RFM69
 * @version 2.0
 * @date 2026-12-11
 *
 * @copyright Copyright (c) 2023-2026
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * @details Provides shared RFM69 radio instance and data logging functionality.
 *          Can be used standalone for data logging or together with remote loads.
 *          RF settings are in config_rf.h; the pins, fixed by the PCB, are below.
 */

#ifndef _UTILS_RF_H
#define _UTILS_RF_H

#include "config_derived.h"
#include "config_rf.h"

#include <RFM69.h>
#include <RFM69registers.h>
#include <SPI.h>

/**
 * @brief The RFM69 pins, as the router PCB wires them
 * @details Not a setting: the traces fix them (validation.h refuses any other value).
 *          A config_rf.h written before they moved here still defines them: the build
 *          stops on a redefinition, delete the two lines from your config_rf.h.
 */
namespace RFConfig
{
inline constexpr uint8_t RF_CS_PIN{ 10 }; /**< SPI Chip Select, D10 (moved from config_rf.h: delete it there) */
inline constexpr uint8_t RF_IRQ_PIN{ 2 }; /**< Interrupt, D2 = INT0 (moved from config_rf.h: delete it there) */
}

inline constexpr bool RF_CHIP_PRESENT{ REMOTE_LOADS_PRESENT || RF_LOGGING_PRESENT };

// Shared RFM69 instance and state
namespace SharedRF
{
// Import RF configuration from config_rf.h
using namespace RFConfig;

/**
 * @brief The RFM69 driver, with a send that cannot block the main loop
 *
 * @details The library's send() waits up to 1 s for a free channel, then waits with no
 *          limit for the "mode ready" and "packet sent" flags: a module that stops
 *          answering (loose wire, brown-out, fault) hangs the main loop there for good,
 *          and with it the override pins, the relays, the dual tariff and the datalog.
 *          sendBounded() sends the same frame, with a limit on each wait.
 */
class BoundedRFM69 : public RFM69
{
public:
  using RFM69::RFM69;

  /**
   * @brief Send a frame without ACK, never blocking for more than a few tens of ms
   * @param toAddress Node ID of the recipient
   * @param buffer The payload
   * @param bufferSize Its size in bytes (RF69_MAX_DATA_LEN at most)
   * @return false when the module did not answer in time: the frame was not sent
   *
   * @details Runs in the main loop only. As the library's send(): the frame goes out
   *          even if the channel was still busy at the end of the wait.
   */
  bool sendBounded(const uint8_t toAddress, const void* buffer, const uint8_t bufferSize)
  {
    writeReg(REG_PACKETCONFIG2, (readReg(REG_PACKETCONFIG2) & 0xFB) | RF_PACKET2_RXRESTART);  // avoid RX deadlocks

    const uint16_t start{ now() };
    while (!canSend() && static_cast< uint16_t >(now() - start) < CSMA_LIMIT_MS)
    {
      receiveDone();
    }

    setMode(RF69_MODE_STANDBY);  // receiver off while the FIFO is filled
    if (!waitFor(REG_IRQFLAGS1, RF_IRQFLAGS1_MODEREADY, MODE_READY_LIMIT_MS))
    {
      return false;
    }

    select();
    _spi->transfer(REG_FIFO | 0x80);
    _spi->transfer(bufferSize + 3);
    _spi->transfer(toAddress);
    _spi->transfer(static_cast< uint8_t >(_address));
    _spi->transfer(0x00);  // control byte: no ACK asked, none sent
    for (uint8_t i = 0; i != bufferSize; ++i)
    {
      _spi->transfer(static_cast< const uint8_t* >(buffer)[i]);
    }
    unselect();

    setMode(RF69_MODE_TX);
    const bool sent{ waitFor(REG_IRQFLAGS2, RF_IRQFLAGS2_PACKETSENT, PACKET_SENT_LIMIT_MS) };
    setMode(RF69_MODE_STANDBY);

    return sent;
  }

private:
  static constexpr uint8_t CSMA_LIMIT_MS{ 20 };        /**< wait for a free channel: one mains cycle at 50 Hz */
  static constexpr uint8_t MODE_READY_LIMIT_MS{ 10 };  /**< a working module is ready within 1 ms */
  static constexpr uint8_t PACKET_SENT_LIMIT_MS{ 50 }; /**< the longest frame (61 bytes) is on air for less than 11 ms */

  static uint16_t now()
  {
    return static_cast< uint16_t >(millis());
  }

  /** @brief Wait for a flag of a status register, limitMs at most. */
  bool waitFor(const uint8_t reg, const uint8_t flag, const uint8_t limitMs)
  {
    const uint16_t start{ now() };
    while ((readReg(reg) & flag) == 0x00)
    {
      if (static_cast< uint16_t >(now() - start) > limitMs)
      {
        return false;
      }
    }
    return true;
  }
};

/**
 * @brief Accessor for the shared RFM69 instance
 * @return Reference to the one and only RFM69 object
 *
 * @details The radio is a function-local static rather than a namespace-scope object
 *          on purpose. A namespace-scope RFM69 would have a dynamic initializer, which
 *          is emitted into `.init_array` whether or not any RF feature is enabled, and
 *          that reference alone drags the whole RFM69 driver (~2.9 kB of flash) into
 *          every build. As a function-local static it is only created if this function
 *          is actually called, so with `RF_CHIP_PRESENT == false` the linker drops it.
 */
inline BoundedRFM69& radio()
{
  static BoundedRFM69 instance{ RF_CS_PIN, RF_IRQ_PIN, IS_RFM69HW };
  return instance;
}

inline bool initialized{ false }; /**< Track initialization state */

/**
 * @brief Send a frame; a module that does not answer is marked as not initialized
 * @details Nothing more is sent until sendResults() has brought the module up again
 *          (it retries the initialization once per datalog period).
 */
inline void send(const uint8_t toAddress, const void* buffer, const uint8_t bufferSize)
{
  if (!radio().sendBounded(toAddress, buffer, bufferSize))
  {
    initialized = false;
  }
}
}

/**
 * @brief Initialize the shared RF module
 * @return true if initialization successful, false otherwise
 */
inline bool initialize_rf()
{
  if constexpr (RF_CHIP_PRESENT)
  {
    if (SharedRF::initialized)
    {
      return true;
    }

    if (!SharedRF::radio().initialize(SharedRF::FREQUENCY,
                                      SharedRF::ROUTER_NODE_ID,
                                      SharedRF::NETWORK_ID))
    {
      return false;
    }

    if constexpr (SharedRF::IS_RFM69HW)
    {
      SharedRF::radio().setHighPower();
    }

    SharedRF::radio().setPowerLevel(SharedRF::POWER_LEVEL);
    SharedRF::initialized = true;

    return true;
  }

  return false;
}

/**
 * @brief Send RF data to gateway
 * @param data Reference to the telemetry data to send
 * @details Sends telemetry data to the gateway node for data logging.
 *          Nothing is sent while the RF module is not initialized: sendResults() retries
 *          the initialization once per datalog period, for the remote loads as well.
 *          Uses fire-and-forget mode (no ACK) for better performance.
 */
template< typename PayloadType >
inline void send_rf_data(const PayloadType& data)
{
  if constexpr (RF_LOGGING_PRESENT)
  {
    if (!SharedRF::initialized)
    {
      return;
    }

    // Send data to gateway without ACK (fire and forget for performance)
    SharedRF::send(SharedRF::GATEWAY_ID, &data, sizeof(data));
  }
}

#endif  // _UTILS_RF_H
