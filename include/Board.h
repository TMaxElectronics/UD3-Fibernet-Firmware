/*
 * The Fibernet board: which pin does what (Board.c sets them up).
 *
 *   RA0  SD card detect (low = card in the slot, pull up)      RB4  SD card chip select
 *   RA2  LED: MIN frame from the UD3                           RB7  LAN9250 reset
 *   RA3  UART TX to the UD3 (PPS, see AppConfig.h)             RB9  LAN9250 chip select
 *   RB2  LED: ethernet                                         RB3  LED: error
 *
 * The LEDs are open drain outputs: low = on.
 */
#ifndef BOARD_INC
#define BOARD_INC

#include <xc.h>

//clocks, interrupt mode, pin directions, DMA on, the run time counter. Before anything else uses the hardware
void BOARD_init(void);

//1 while a card is in the SD slot
unsigned BOARD_isCardPresent(void);

#define BOARD_LED_MIN_ON()      LATACLR = _LATA_LATA2_MASK
#define BOARD_LED_MIN_OFF()     LATASET = _LATA_LATA2_MASK
#define BOARD_LED_MIN_TOGGLE()  LATAINV = _LATA_LATA2_MASK

#define BOARD_LED_ETH_ON()      LATBCLR = _LATB_LATB2_MASK
#define BOARD_LED_ETH_OFF()     LATBSET = _LATB_LATB2_MASK
#define BOARD_LED_ETH_TOGGLE()  LATBINV = _LATB_LATB2_MASK

#define BOARD_LED_ERR_ON()      LATBCLR = _LATB_LATB3_MASK
#define BOARD_LED_ERR_OFF()     LATBSET = _LATB_LATB3_MASK
#define BOARD_LED_ERR_TOGGLE()  LATBINV = _LATB_LATB3_MASK

#define BOARD_ETH_CS            LATBbits.LATB9
#define BOARD_ETH_RST           LATBbits.LATB7

#endif
