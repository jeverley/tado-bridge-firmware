/* Host test of a HomeKit write over the bridge's own port
 * (src/local/local_port.c): with LOCAL_SEND=0 the controller gets an error
 * and reads the old value back; with 1 the command goes out. The stand-ins
 * are those of test_hk_accessories.c and test_local_port.c, without the
 * former's port. */
#define zone_model_port_command    unused_port_command
#define zone_model_port_serial     unused_port_serial
#define zone_model_port_set_serial unused_port_set_serial
#define main                       hk_accessories_main
#include "test_hk_accessories.c"
#undef zone_model_port_command
#undef zone_model_port_serial
#undef zone_model_port_set_serial
#undef main

#define main local_port_main
#include "test_local_port.c"
#undef main

int main(void) {
    const bool     sends = LOCAL_SEND;
    const HAPError want  = sends ? kHAPError_None : kHAPError_InvalidState;
    zone_model_reset();
    CHECK(zone_model_room_add(5, "Office") == zone_model_slot(0));
    zone_model_device_set(7, 5, ZONE_KIND_VALVE); /* a room is shown once it has a device */
    CHECK(zone_model_set_setpoint(5, 2000) && zone_model_set_mode(5, true));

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
