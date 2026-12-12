# The router PCB wires the RFM69 IRQ to D2: another pin, set in utils_rf.h, is refused.
replace 'RF_LOGGING_PRESENT{ false }' 'RF_LOGGING_PRESENT{ true }'
replace_rf_pins 'RF_IRQ_PIN{ 2 }' 'RF_IRQ_PIN{ 3 }'
expect='The router PCB wires RF_IRQ_PIN to D2'
