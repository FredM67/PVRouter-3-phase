# A config_rf.h written before the RFM69 pins moved to utils_rf.h: the build stops on the
# redefinition, even without RF (validation.h always includes utils_rf.h).
replace 'POWER_LEVEL{ 31 };' 'POWER_LEVEL{ 31 }; inline constexpr uint8_t RF_CS_PIN{ 10 };'
expect='RFConfig::RF_CS_PIN'
