#ifndef IMU_H
#define IMU_H

#include <stdint.h>
#include <stdbool.h>

void  imu_init(void);
void  imu_calibrate(void);
void  imu_update(void);
float imu_yaw_deg(void);
float imu_gyro_z_dps(void);
bool  imu_is_present(void);

#endif