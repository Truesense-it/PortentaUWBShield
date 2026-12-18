// SPDX-License-Identifier: MIT
// Copyright (c) 2025 Truesense Srl

#include "Arduino.h"
#include "SPI.h"
#include "UWB.hpp"

#include "UWBSessionManager.hpp"

/**************************************************************************************
 * NAMESPACE
 **************************************************************************************/


extern "C" int runtime_log_level;

extern "C" void logCB(const char *str)
{
   UWB_::printMessage(str);
}

extern "C" void SystemCallback(uwb::NotificationType opType, void *pData)
{
    NotificationDispatcher::DispatchNotification(opType, pData);  
}


#ifdef EARLY_AUTOSTART_FREERTOS
EARLY_AUTOSTART_FREERTOS
#endif

HandlerEntry NotificationDispatcher::handlers[MAX_HANDLERS] = {};
Print* UWB_::printer = nullptr; 


UWB_::UWB_()
{
    
}

void UWB_::begin(Print& printInterface, uwb::LogLevel logLevel)
{
    //BaseType_t xReturned;
    printer=&printInterface;
    UWBHAL.setLogLevel(logLevel);
    UWBHAL.setPrintCallback(logCB);
   
    vTaskPrioritySet(NULL,1);

    // A second begin() must not trust the HAL's own "initialized" flag: ask the
    // chip. If the stack is still up, there is nothing to do. If it is not, clear
    // the flag with deinitialize() so that initialize() really runs again.
    if (stackUp) {
        uwb::DeviceState devState = uwb::DeviceState::NOT_INITIALIZED;
        if (UWBHAL.getDeviceState(devState) == uwb::Status::SUCCESS &&
            devState != uwb::DeviceState::NOT_INITIALIZED &&
            devState != uwb::DeviceState::UNKNOWN) {
            UWBHAL.Log_D("begin: UWB stack already up, skipping initialize");
            return;
        }
        UWBHAL.deinitialize();
        stackUp = false;
    }

    stackUp = (initUWB() == (uint8_t)uwb::Status::SUCCESS);
}
void UWB_::end(void)
{
    // deinitialize() shuts the stack down and clears the HAL's "initialized"
    // flag. shutdown() alone leaves the flag set, so a later begin() would skip
    // the initialisation and the stack would stay down until a reset.
    stackUp = false;
    if (UWBHAL.deinitialize() != uwb::Status::SUCCESS) {
        UWBHAL.Log_E("ShutDown Failed");
    }
}




uint8_t UWB_::initUWB(void)
{
    uwb::Status status;
    uwb::DeviceInfo devInfo;
	
    // Initialize the UWB stack
    status=UWBHAL.initialize(&SystemCallback);

    if (status != uwb::Status::SUCCESS) {
        UWBHAL.Log_E("Init Failed");
        return status;
    }
    
    UWBHAL.Log_D("init done");
    status = UWBHAL.getDeviceInfo(devInfo);
    
    //printDeviceInfo(&devInfo);
    if (status != uwb::Status::SUCCESS) {
        UWBHAL.Log_E("GetDeviceInfo() Failed");
        return status;
    }

    return (uint8_t) status;
    
}

void UWB_::deInitUWB(void)
{
    // Same as end(): deinitialize() also clears the HAL's "initialized" flag.
    stackUp = false;
    if (UWBHAL.deinitialize() != uwb::Status::SUCCESS) {
        UWBHAL.Log_E("ShutDown Failed");
    }
}

uint8_t UWB_::state()
{
	uwb::DeviceState state;
    return (uint8_t) UWBHAL.getDeviceState(state);
}


void UWB_::printMessage(const char *message)
{
     if (printer) {
            printer->print(message);
        } 
}

UWB_ &UWB_::getInstance()
{
    static UWB_ instance;

    return instance;
}

UWB_ &UWB = UWB.getInstance();
