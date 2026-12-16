# Crafter 2008 KI906 fuel and KLA906 heating / HVAC read research (2026-12-16)

Static definitions extracted from the authorized local SpeedGarage ODIS OS VN83X compiled databases. The vehicle itself was not connected or queried during this research. The July/September 2026 VCDS scans confirm 96 LT3 Instruments (SW 9064481521, HW 9064461121, dataset 32 774, CRFT_KOMBI_32_774.rod) and 9C LT3 HVAC (SW 2514450200, HW 9068300485, dataset 21 1, CRFT_KLIMA_21_1.rod with unsupported-data marker). Base definitions are not proof that each read is inherited by the exact installed ECU variant.

## OBD routing

All are KWP_CAN_D, ISO 14230-3 over ISO 15765-2, PhysLink_CAN1, 500000 bit/s. These are actual named numeric communication parameters from the ODIS data; not inferred from logical addresses.

| ECU | Logical link | Request CAN ID | Response CAN ID | ODIS database / route record compressed offset |
|---|---|---|---|---|
| KI906 (96 instruments) | LL_DashBoardLT3KWP2000CANISO | 0x796 | 0x797 | KI906.bv.db 0x4A41D |
| KLA906 (9C HVAC) | LL_AirCondiLT3KWP2000CANISO | 0x791 | 0x4F1 | KLA906.bv.db 0x28F1F |
| ZHZ906 (optional fuel-fired booster) | LL_AuxilHeateFuelLT3KWP2000CANISO | 0x73B | 0x4FB | ZHZ906.bv.db 0x7FB0 |
| STH906 (optional water parking heater) | LL_ParkiHeateWaterLT3KWP2000CANISO | 0x739 | 0x4F9 | STH906.bv.db 0x8A3C |
| PTC9063 (optional electric booster) | LL_AuxilHeateElectLT3KWP2000CANISO | 0x72E | 0x4EE | PTC9063.bv.db 0xB3B1 |

Sources: `C:\ProgramData\OS\MCD-Projects\VWMCD\VN83X\0.0.0@*.bv.db` and `0.0.0@VI_VN83X.vi.db`. Logical link records respectively 0x35C, 0x4D6, 0x50C, 0x578, 0x542. No proprietary database copied.

## Fuel tank remaining

KI906 request record 0x243D1, RQ_Read_Tank_Value_Read, application payload `21 7D`. Response record 0x29C38, PR_Read_Tank_Value_Read, prefix `61 7D`.

| Reassembled application payload offset (zero-based) | DOP | Interpretation |
|---|---|---|
| 2..3 | Fuel_in_Litres (DOP at 0xC53) | Unsigned 16-bit, 1 L per count, likely high byte first (verify bytes against live reference) |
| 4 | Fuel_in_Percent (DOP at 0xBF1) | Unsigned 8-bit, 1 % per count |

Expected application length 5 bytes. Reject wrong reply/prefix, stale data and implausible values, including percentage above 100. Do not infer tank capacity from a guessed factory size and do not assume immediate unsmoothed tank sender measurements. Validate against independent known fill levels; reserve and remaining range remain estimates. Standard ECU PID 2F was absent from the previously audited BA/5176 Mode 01 support table; this is a separate instrument-cluster read. ECU fuel flow 21 0F field 3 is a different signal and can support range estimation when independently verified. 21 06 is tank *coding* read, not current fuel level; not needed.

External corroboration:
- https://scandoc.online/last/1/79/18/6/0/11 lists fuel litres and percent for Crafter 2.5 TDI instrument diagnostics; demonstrated ECU version differs from this installed vehicle.
- https://vehicles.ruptela.com/vehicle/1200 lists fuel level in litres and percent through OBD on 2006-2011 Crafter, availability trim-dependent.
- https://github.com/berikobama/vw-crafter-can-ids/blob/main/docs/canmap.md describes a separate body CAN 0x00C D6 fuel-level candidate (2014 vehicle); not direct OBD traffic and not used as a fallback without physical evidence.

## Factory HVAC / front heater (KLA906)

| Request | Reply prefix | Data |
|---|---|---|
| 21 49 | 61 49 | Sensor values: byte 2 front refrigerant pressure (0.5 bar/count); byte 3 evaporator temperature (0.5*raw - 40 Celsius); byte 4 cabin temperature (0.2 Celsius/count) |
| 21 42 | 61 42 | Front temperature setting (byte 2; 15..29 Celsius DOP, scale still to verify), percentage setting (byte 3); optional roof/underfloor fields vary |
| 21 52 | 61 52 | Front blower actual airflow request/status percentage byte 2, variant-dependent roof/underfloor |
| 21 44 | 61 44 | Specified airflow |
| 21 40 | 61 40 | Flap feedback position percentages |
| 21 43 | 61 43 | Specified flap positions |
| 21 48 | 61 48 | PTC electric heater demand (byte 2), parking heater stage demand (byte 3) |
| 21 46 | 61 46 | Auxiliary radiator fan stages (bytes 2,3) and auxiliary coolant pump demand (byte 4); some variants have compressor clutch byte 5 |
| 21 41 | 61 41 | Front refrigerant circuit, evaporator temperature and compressor command |
| 21 51 | 61 51 | Supply voltage |
| 21 3B | 61 3B | A/C off reasons/status |

Request offsets: 0xFB91 (49), 0x1C4A9 (42), 0x1C339 (52), 0x1C44D (44), 0x1C395 (40), 0x1C505 (43), 0xFC49 (48), 0xFD5D (46), 0xFB34 (41), 0x1A527 (51), 0x1B448 (3B). Example response offsets 0x144F7 (49), 0x1DF29 (42), 0x1DC59 (52), 0x14640 (48), 0x14815 (46); variants differ in optional fields. Cabin temp DOP 0x4060, pressure 0x48D1, evaporator 0x511A. The database explicitly allows default substituted readings for faulty sensors; value alone cannot prove sensor validity. Do not treat demand as independently measured actuation. Confirm exact variant and valid fresh data parked before promoting fields. Potential exact variant KLA906_TM_0001 appears in database at 0x2AAE8.

External: https://scandoc.online/last/1/79/18/6/0/12 documents similar-model HVAC data including interior temperature, setpoint, fans, flap positions, refrigerant and heater states; example ECU version differs.

## Optional factory heaters

ZHZ906 / STH906 request `21 01`, response `61 01`. Definitions include state, state duration, fuel metering pump target frequency, combustion fan target voltage, glow plug duty cycle, regulating / overheat / flame sensor temperatures, and supply voltage. Example offsets (request/response): ZHZ906 0x51EB/0x63B4; STH906 0x59B9/0x6B7F. PTC9063 read 21 01 includes electrical consumption and element temperatures, 21 02 includes output demand. None of ZHZ, STH or PTC was identified in the four prior VCDS scans; availability on this individual vehicle remains unconfirmed. Cabin HVAC may report its requests even without an auxiliary heater. The aftermarket Vevor BLE heater is a separate integration, not assumed to be on OEM CAN.

No heater control messages, coding, actuation, or movement of vehicle systems were performed. Use an isolated, bounded read-only test with correct ECU identity, responses validated and no autonomous vehicle control.
