# 9 loads at most with the other outputs too: the limit does not depend on the output type.
replace 'SERIAL_OUTPUT_TYPE = SerialOutputType::IoT' 'SERIAL_OUTPUT_TYPE = SerialOutputType::JSON'
replace 'NO_OF_DUMPLOADS{ 3 }' 'NO_OF_DUMPLOADS{ 10 }'
replace $'Load::local(5),\n  Load::local(6),\n  Load::local(7)' $'Load::local(3),\n  Load::local(5),\n  Load::local(6),\n  Load::local(7),\n  Load::local(8),\n  Load::local(9),\n  Load::local(10),\n  Load::local(11),\n  Load::local(12),\n  Load::local(13)'
replace 'loadPrioritiesAtStartup[NO_OF_DUMPLOADS]{ 0, 1, 2 }' 'loadPrioritiesAtStartup[NO_OF_DUMPLOADS]{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }'
expect='9 dump loads at most'
