/* Host test of a HomeKit write through bridge/command.c: with BRIDGE_SEND=0
 * the controller gets an error and reads the old value back; with 1 the
 * command goes out. The stand-ins are those of test_hk_accessories.c and
 * test_command.c, without the former's of the framework. */
#define command_send           unused_command_send
#define device_slot_serial_get unused_serial_get
#define device_slot_serial_set unused_serial_set
#define main                   hk_accessories_main
#include "test_hk_accessories.c"
#undef command_send
#undef device_slot_serial_get
#undef device_slot_serial_set
#undef main

#define main command_main
#include "test_command.c"
#undef main

int main(void) {
    const bool     sends = BRIDGE_SEND;
    const HAPError want  = sends ? kHAPError_None : kHAPError_InvalidState;
    zone_reset();
    device_reset();
    CHECK(zone_add(5, "Office") == bridge_zone_slot_get(0));
    device_zone_set(7, 5, BRIDGE_KIND_VALVE); /* a room is shown once it has a device */
    CHECK(zone_target_set(5, 2000) && zone_mode_set(5, true));

    const HAPAccessory                *z = &hk_zone_accessories[0];
    const HAPService                  *svc;
    const HAPFloatCharacteristic      *sp  = (const void *)find_char(z->services, 0x34, &svc);
    HAPFloatCharacteristicWriteRequest wrq = {.characteristic = sp, .service = svc, .accessory = z};
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 21.5f, NULL) == want);
    float v;
    CHECK(read_float(z, 0x34, &v) == kHAPError_None && NEAR(v, sends ? 21.50f : 20.00f));

    const HAPUInt8Characteristic      *ts  = (const void *)find_char(z->services, 0x32, &svc);
    HAPUInt8CharacteristicWriteRequest mrq = {.characteristic = ts, .service = svc, .accessory = z};
    CHECK(ts->callbacks.handleWrite(
              NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Off, NULL)
          == want);
    uint8_t u;
    CHECK(read_u8(z, 0x32, &u) == kHAPError_None
          && u
                 == (sends ? kHAPCharacteristicValue_TargetHeatingCoolingState_Off
                           : kHAPCharacteristicValue_TargetHeatingCoolingState_Heat));
    CHECK_EQ(pushed, sends ? 2 : 0);
    return TEST_REPORT("test_hk_send");
}
