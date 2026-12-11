# The router PCB wires the RFM69 chip select to D10: another pin, set in utils_rf.h, is refused.
replace 'RF_LOGGING_PRESENT{ false }' 'RF_LOGGING_PRESENT{ true }'
replace_rf_pins 'RF_CS_PIN{ 10 }' 'RF_CS_PIN{ 9 }'
expect='The router PCB wires RF_CS_PIN to D10'
