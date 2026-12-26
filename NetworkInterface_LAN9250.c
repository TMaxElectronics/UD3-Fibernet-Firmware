#include <xc.h>
#include <stdint.h>
#include <stdarg.h>

#include "FreeRTOS.h"
#include "FreeRTOSIPConfig.h"
#include "FreeRTOS_IP.h"

#include "NetworkInterface.h"
#include "NetworkBufferManagement.h"

#include "LAN9250.h"
#include "SerialLink.h"
#include "LED.h"
#include "FiberComms.h"

/* INTERNAL API FUNCTIONS. */
BaseType_t xNetworkInterfaceInitialise( void ){
    ETH_init();
    return pdPASS;
}

BaseType_t xNetworkInterfaceOutput( NetworkBufferDescriptor_t * const pxNetworkBuffer, BaseType_t xReleaseAfterSend ){
    BaseType_t result = ETH_writePacket(pxNetworkBuffer->pucEthernetBuffer, pxNetworkBuffer->xDataLength);
    if(xReleaseAfterSend != pdFALSE){
        vReleaseNetworkBufferAndDescriptor(pxNetworkBuffer);
    }
    return result;
}
/* coverity[misra_c_2012_rule_8_6_violation] */
/* "vNetworkInterfaceAllocateRAMToBuffers" is declared but never defined.
The following function is only used when BufferAllocation_1.c is linked in the project. */
void vNetworkInterfaceAllocateRAMToBuffers( NetworkBufferDescriptor_t pxNetworkBuffers[ ipconfigNUM_NETWORK_BUFFER_DESCRIPTORS ] ){
    
}

/* "xGetPhyLinkStatus" is provided by the network driver. */
/* coverity[misra_c_2012_rule_8_6_violation] */
BaseType_t xGetPhyLinkStatus( void ){
    //SERIAL_print("checked link\r\n");
    return ETH_CheckLinkUp() ? pdTRUE : pdFALSE;
}

void vLoggingPrintf( const char *pcFormatString, ... ){
    va_list arg;
    va_start(arg, pcFormatString);
    SERIAL_vprintDebug(pcFormatString, arg);
    va_end(arg);
}

void vApplicationIPNetworkEventHook( eIPCallbackEvent_t eNetworkEvent ){
    /* Check this was a network up event, as opposed to a network down event. */
    if( eNetworkEvent == eNetworkUp )
    {
        LED_ethDHCPStateChangeHook(1);
        COMMS_eventHook(ETH_DHCP_SUCCESS);
    }else{
        LED_ethDHCPStateChangeHook(0);
    }
}

BaseType_t xApplicationGetRandomNumber( uint32_t *pulNumber ){
    *pulNumber = rand();
    return pdTRUE;
}

BaseType_t xApplicationDNSQueryHook( const char *pcName ){
    return pdFALSE;
}

uint32_t ulApplicationGetNextSequenceNumber( uint32_t ulSourceAddress, uint16_t usSourcePort, uint32_t ulDestinationAddress, uint16_t usDestinationPort ){
    return rand();
}