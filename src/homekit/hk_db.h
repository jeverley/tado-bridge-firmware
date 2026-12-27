#ifndef HK_DB_H
#define HK_DB_H

/* The services every HomeKit accessory carries (src/homekit/hk_db.c). */

#include "HAP.h"

/* Characteristics in the three services, for the event and read context
 * arrays: 8 + 2 + 4, plus the three services themselves. */
#define HK_DB_ATTRIBUTES (8u + 2u + 4u + 3u)

extern const HAPService accessoryInformationService;
extern const HAPService hapProtocolInformationService;
extern const HAPService pairingService;

/* The Accessory Information service of a device accessory: as
 * accessoryInformationService, but its name, model and serial number are
 * read through these (src/homekit/hk_device_db.c). */
extern const HAPService deviceInformationService;
HAPError                hk_db_device_name_read(HAPAccessoryServerRef                    *server,
                                               const HAPStringCharacteristicReadRequest *request,
                                               char                                     *value,
                                               size_t                                    maxValueBytes,
                                               void                                     *context);
HAPError                hk_db_device_model_read(HAPAccessoryServerRef                    *server,
                                                const HAPStringCharacteristicReadRequest *request,
                                                char                                     *value,
                                                size_t                                    maxValueBytes,
                                                void                                     *context);
HAPError                hk_db_device_serial_read(HAPAccessoryServerRef                    *server,
                                                 const HAPStringCharacteristicReadRequest *request,
                                                 char                                     *value,
                                                 size_t                                    maxValueBytes,
                                                 void                                     *context);

#endif
