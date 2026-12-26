/*******************************************************************************
* File Name: communication_api.c  
* Version 1.0
*
* Description:
* This file is created by the author . This contains definitions of APIs 
* used in structure 'CyBtldr_CommunicationsData' defined in cybtldr_api.h ,
* using SPI commuincations component 
********************************************************************************/

#include "communication_api.h"
#include <xc.h>
#include <string.h>
#include "SerialLink.h"
#include "FreeRTOS.h"
#include "task.h"




/*******************************************************************************
* Function Name: BOOT_commOpen
********************************************************************************
*
* Summary:
*  Initializes the communications component : In this case UART
*
* Parameters:  
*  void
*
* Return: 
*  Returns a flag to indicate whether the operation was successful or not
*
*
*******************************************************************************/
int BOOT_commOpen(void)
{
	//UART_Start();
	return(CYRET_SUCCESS);
}


/*******************************************************************************
* Function Name: BOOT_commClose
********************************************************************************
*
* Summary:
*  Clears the status and stops the communications component (UART).
*
* Parameters:  
*  void
*
* Return: 
*  Returns a flag to indicate whether the operation was successful or not
*
*
*******************************************************************************/
int BOOT_commClose(void)
{
	//UART_Stop();
	return(CYRET_SUCCESS);
}

/*******************************************************************************
* Function Name: BOOT_commWrite
********************************************************************************
*
* Summary:
*  Writes the specified number of bytes using the communications component (UART)
*
* Parameters:  
*  wrData - Pointer to write data buffer
*  byteCnt - No. of bytes to be written 
*
* Return: 
*  Returns a flag to indicate whether the operation was successful or not
*
*
*******************************************************************************/
int BOOT_commWrite(uint8_t* wrData, int byteCnt)
{
    if(byteCnt <= 0) return(CYRET_SUCCESS);
    
    //The buffer is only queued here and sent later by the send task, while the caller (cybtldr_api.c) reuses its
    //buffer for the next packet and frees it right after the last one. So queue a copy that the send task frees.
    uint8_t * copy = pvPortMalloc(byteCnt);
    if(copy == NULL) return(CYRET_ERR_COMM_MASK);
    memcpy(copy, wrData, byteCnt);
    SERIAL_queBuffer(copy, byteCnt, 1);
	return(CYRET_SUCCESS);
}


/*******************************************************************************
* Function Name: BOOT_commRead
********************************************************************************
*
* Summary:
*  Reads the specified number of bytes usign the communications component (UART)
*
* Parameters:  
*  rdData - Pointer to read data buffer
*  byteCnt - No. of bytes to be read 
*
* Return: 
*  Returns a flag to indicate whether the operation was successful or not
*
*
*******************************************************************************/
int BOOT_commRead(uint8_t* rdData, int byteCnt)
{
    int bytesRead=0;
    uint32_t timeout = 400;
    while(1){
        //take what has arrived so far
        uint32_t count = SERIAL_rawRead(rdData, byteCnt - bytesRead);
        rdData += count;
        bytesRead += count;
        
        //done? (checked before the timeout: the last try counts too)
        if(bytesRead >= byteCnt) break;
        
        if(--timeout == 0) return(CYRET_ERR_COMM_MASK);
        vTaskDelay(1);
    }
    
	return(CYRET_SUCCESS);
}

/* [] END OF FILE */

