//--------------------------------------------------------------------
// Joseph Steidel
// November 2026
//          Panasonic CT-20G7DF IR remote (EUR501450 replacement)
//
//          ECCP2 (Enhanced PWM on TMR2) drives the IR LED on RC1 at
//          ~36.7 kHz. The IR receiver output is on RC0: idle high, low
//          while it sees the carrier.
//
// PIC18F25K22 @ 64 MHz (16 MHz HFINTOSC with 4x PLL)
// Jumpers: IR_TX on, 5V on. No RC0-RB7 wire needed.
//-------------------------------------------------------------------
/*
© [2026] Microchip Technology Inc. and its subsidiaries.

    Subject to your compliance with these terms, you may use Microchip 
    software and any derivatives exclusively with Microchip products. 
    You are responsible for complying with 3rd party license terms  
    applicable to your use of 3rd party software (including open source  
    software) that may accompany Microchip software. SOFTWARE IS ?AS IS.? 
    NO WARRANTIES, WHETHER EXPRESS, IMPLIED OR STATUTORY, APPLY TO THIS 
    SOFTWARE, INCLUDING ANY IMPLIED WARRANTIES OF NON-INFRINGEMENT,  
    MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE. IN NO EVENT 
    WILL MICROCHIP BE LIABLE FOR ANY INDIRECT, SPECIAL, PUNITIVE, 
    INCIDENTAL OR CONSEQUENTIAL LOSS, DAMAGE, COST OR EXPENSE OF ANY 
    KIND WHATSOEVER RELATED TO THE SOFTWARE, HOWEVER CAUSED, EVEN IF 
    MICROCHIP HAS BEEN ADVISED OF THE POSSIBILITY OR THE DAMAGES ARE 
    FORESEEABLE. TO THE FULLEST EXTENT ALLOWED BY LAW, MICROCHIP?S 
    TOTAL LIABILITY ON ALL CLAIMS RELATED TO THE SOFTWARE WILL NOT 
    EXCEED AMOUNT OF FEES, IF ANY, YOU PAID DIRECTLY TO MICROCHIP FOR 
    THIS SOFTWARE.
*/
#include "mcc_generated_files/system/system.h"
#pragma warning disable 520     // warning: (520) function "xyz" is never called
#pragma warning disable 1498    // fputc.c:16:: warning: (1498) pointer (unknown)

#define LED_OFF            0     // ECCP2 duty value that keeps the IR LED dark

//--------------------------------------------------------------------
// Carrier settings
//   PWM period = (PR2 + 1) * 4 * Tosc * (TMR2 prescale 4) = (PR2 + 1) * 0.25 us
//   PR2 = 108 -> 27.25 us -> 36.70 kHz (Panasonic carrier)
//   The ECCP2 duty value is 10 bits, out of 4 * (PR2 + 1) for a full period.
//--------------------------------------------------------------------

#define PR2_DEFAULT        108   // 36.7 kHz
#define DUTY_PCT_DEFAULT   10    // LED on time
#define DUTY_PCT_MAX       33    // hard pulse limit, LED pulse rating and 3.3V supply

//--------------------------------------------------------------------
// Panasonic timing (us). T = 432 us.
//--------------------------------------------------------------------
#define HDR_MARK_US        3456  // 8T header mark
#define HDR_SPACE_US       1728  // 4T header space
#define BIT_MARK_US        432   // 1T mark that starts every bit
#define ZERO_SPACE_US      432   // 1T space means bit is 0
#define ONE_SPACE_US       1296  // 3T space means bit is 1

#define LED_CARRIER_ON()   ECCP2_LoadDutyValue(ledOnDuty)
#define LED_CARRIER_OFF()  ECCP2_LoadDutyValue(LED_OFF)

//--------------------------------------------------------------------
// Panasonic frame: 6 bytes, each sent LSB first
//   [0] [1]  0x02 0x20  Panasonic manufacturer code
//   [2]      0x80       device: TV
//   [3]      0x00       subdevice
//   [4]      function   which button
//   [5]      checksum   [2] ^ [3] ^ [4]
//--------------------------------------------------------------------

#define PANA_OEM1          0x02  // byte [0]   
#define PANA_OEM2          0x20  // byte [1]
#define PANA_DEVICE        0x80  // byte [2] (means tv)
#define PANA_SUBDEVICE     0x00  // byte [3] (subset of tv)
#define FRAME_BYTES        6     // total bytes in a frame

#define FN_VOL_UP          0x20  // VOL up: TOP board button, 'd' key, L loopback test
#define FN_VOL_DOWN        0x21  // VOL down: BOT board button, 'a' key

//--------------------------------------------------------------------
// Board pushbuttons: 10k pull-ups to VCC, switch to GND, so pressed = 0
//   TOP (RA2) = VOL up, BOT (RA3) = VOL down. Hold to keep sending.
//--------------------------------------------------------------------
#define DEBOUNCE_MS        20

typedef enum {
    BOARD_TOP, BOARD_BOT
} boardButton_t;

//--------------------------------------------------------------------
// TMR1 timing for the transmitter: FOSC/4, 1:1 -> 16 counts per us
//--------------------------------------------------------------------

#define TMR1_COUNTS_PER_US 16UL
#define HDR_MARK_COUNTS    (HDR_MARK_US * TMR1_COUNTS_PER_US)     //55296
#define HDR_SPACE_COUNTS   (HDR_SPACE_US * TMR1_COUNTS_PER_US)    //27648
#define BIT_MARK_COUNTS    (BIT_MARK_US * TMR1_COUNTS_PER_US)     //6912
#define ZERO_SPACE_COUNTS  (ZERO_SPACE_US * TMR1_COUNTS_PER_US)   //6912
#define ONE_SPACE_COUNTS   (ONE_SPACE_US * TMR1_COUNTS_PER_US)    //20736
#define IDLE_COUNTS        (1000 * TMR1_COUNTS_PER_US)            //16000 = 1 ms

typedef enum {TX_IDLE, TX_HDR_MARK, TX_HDR_SPACE, TX_BIT_MARK, TX_BIT_SPACE, TX_STOP_MARK
} txState_t;

//--------------------------------------------------------------------
// IR receiver capture (RC0), timed with TMR3: FOSC/4, 1:8 -> 2 ticks per us
//--------------------------------------------------------------------
#define RX_TICKS_PER_US    2
#define RX_MAX_INTERVALS   110    // a frame is 99: 2 header + 96 bits + 1 stop
#define RX_START_TICKS     40000  // 20 ms: give up if no IR starts
#define RX_END_TICKS       20000  // 10 ms with no change means frame is over

//--------------------------------------------------------------------
// Decoding: the 0/1 cutoff sits halfway between the sent timings
//--------------------------------------------------------------------
#define FRAME_BITS         48
#define RX_FRAME_INTERVALS 99                          // 2 header + 96 bits + 1 stop
#define RX_HDR_MIN_TICKS   (2000 * RX_TICKS_PER_US)    // header mark: anything over 2 ms
#define RX_ONE_MIN_TICKS   (864 * RX_TICKS_PER_US)     // space over 864 us -> 1 (between 432 and 1296)

typedef enum {DECODE_OK, DECODE_TOO_SHORT, DECODE_NO_HEADER, DECODE_BAD_CHECKSUM
    
} decodeResult_t;

//--------------------------------------------------------------------
// Settings you can change from PuTTY (for tuning at the TV)
//--------------------------------------------------------------------
#define PR2_MIN            95     // 41.67 kHz
#define PR2_MAX            120    // 33.06 kHz
#define REPEAT_MAX         5      // most frames per key press
#define REPEAT_GAP_MS      75     // gap between repeated frames
#define NOT_HEX            0xFF

volatile uint8_t transmitStart = false;

uint8_t repeatCount = 1;     // frames sent per key press
uint8_t rxFrame[FRAME_BYTES];
uint8_t txFrame[FRAME_BYTES];
uint8_t carrierPR2 = PR2_DEFAULT;
uint8_t dutyPercent = DUTY_PCT_DEFAULT;
uint16_t ledOnDuty = 0;         // ECCP2 duty value that turns the LED on
uint16_t rxIntervals[RX_MAX_INTERVALS];  // mark, space, mark, space, ... in TMR3 ticks
uint8_t rxCount = 0;

uint16_t tmr3Read(void);
uint8_t irCapture(void);
uint8_t findButton(char key);
uint8_t hexValue(char c);
bool sendFrame(void);
bool boardButtonPressed(boardButton_t button);

char waitForKey(void);

void carrierApply(void);
void carrierPrint(void);
void buildFrame(uint8_t function);
void printFrame(void);
void myTMR1ISR(void);
void tmr3Clear(void);
void printCapture(void);
void printButtonMenu(void);
void printDecode(decodeResult_t result);
void sendButton(uint8_t index);
void sendFunction(uint8_t function, const char *name);
void sendCustomCode(void);
void setRepeatCount(void);
void sendWhileHeld(boardButton_t button, uint8_t function, const char *name);

decodeResult_t irDecode(void);

//--------------------------------------------------------------------
// EUR501450 buttons: PuTTY key -> Panasonic function code (byte [4])
//--------------------------------------------------------------------
typedef struct {
    char key;           // Putty key that sends it
    uint8_t function;   // byte of the frame
    const char *name;   // shown in the menu
} remoteButton_t;
  
    const remoteButton_t remoteButtons[] = {
           {'p', 0x3D, "POWER"},
           {'m', 0x32, "MUTE"},
           {'v', 0x05, "TV/VIDEO"},
           {'d', FN_VOL_UP, "VOL > (up) (Also Top Button)"},
           {'a', FN_VOL_DOWN, "VOL < (down) (Also Bottom Button)"},
           {'w', 0x34, "CH ^ (up)"},
           {'s', 0x35, "CH v (down)"},
           {'e', 0x52, "ACTION (menu)"},
           {'1', 0x10, "1"},
           {'2', 0x11, "2"},
           {'3', 0x12, "3"},
           {'4', 0x13, "4"},
           {'5', 0x14, "5"},
           {'6', 0x15, "6"},
           {'7', 0x16, "7"},
           {'8', 0x17, "8"},
           {'9', 0x18, "9"},
           {'0', 0x19, "0"},
           {'r', 0x37, "R-TUNE"},
           {'i', 0x39, "RECALL"}, 
    };

#define NUM_BUTTONS         (sizeof(remoteButtons) / sizeof(remoteButtons[0]))
#define NO_BUTTON           0xFF
#define SEND_TIMEOUT_MS     200         // one frame takes about 55 ms
    
/*
    Main application
*/

void main(void) {
    
    uint8_t i;
    uint8_t button;
    char cmd;
    SYSTEM_Initialize();

    
    // If using interrupts in PIC18 High/Low Priority Mode you need to enable the Global High and Low Interrupts 
    // If using interrupts in PIC Mid-Range Compatibility Mode you need to enable the Global and Peripheral Interrupts 
    // Use the following macros to: 

    // Enable the Global Interrupts 
    //INTERRUPT_GlobalInterruptEnable(); 

    // Disable the Global Interrupts 
    //INTERRUPT_GlobalInterruptDisable(); 

    // Enable the Peripheral Interrupts 
    //INTERRUPT_PeripheralInterruptEnable(); 

    // Disable the Peripheral Interrupts 
    //INTERRUPT_PeripheralInterruptDisable();
    
    
    ECCP2_LoadDutyValue(LED_OFF); //Config IR led off
    INTCONbits.RBIE = 0;          // PORTB change interrupt is not used
    carrierApply();
    ANSELAbits.ANSA2 = 0;           // RA2 (TOP button) digital, not analog
    ANSELAbits.ANSA3 = 0;           // RA3 (BOT button) digital, not analog
    TRISAbits.TRISA2 = 1;           // both are inputs
    TRISAbits.TRISA3 = 1;
    __delay_ms(10);               // give EUSART1 time to settle 
    TMR1_OverflowCallbackRegister(myTMR1ISR);
    INTERRUPT_PeripheralInterruptEnable(); 
    INTERRUPT_GlobalInterruptEnable(); 
    
    
    printf("Panasonic CT-20G7DF remote\r\n");
    carrierPrint();
    printf("Press ? for the menu\r\n");
    
    for (;;) {
        
        //--------------------------------------------
        // Board buttons: TOP = VOL up, BOT = VOL down, hold to repeat
        //--------------------------------------------
        if (boardButtonPressed(BOARD_TOP) == true) {
            sendWhileHeld(BOARD_TOP, FN_VOL_UP, "VOL > (up) [TOP]");
        }
        if (boardButtonPressed(BOARD_BOT) == true) {
            sendWhileHeld(BOARD_BOT, FN_VOL_DOWN, "VOL < (down) [BOT]");
        }
        
        if (EUSART1_IsRxReady()) {
            cmd = (char) EUSART1_Read();
            switch (cmd) {
                case '?':
                    printf("-------------------------------------------------\r\n");
                    carrierPrint();
                    printf("-------------------------------------------------\r\n");
                    printf("?: help menu\r\n");
                    printf("o: k\r\n");
                    printf("Z: Reset processor\r\n");
                    printf("z: Clear the terminal\r\n");
                    printf("h: send one header-length burst (3456 us)\r\n");
                    printf("b: send one bit-length burst (432 us)\r\n");
                    printf("F: build the Vol+ test frame and print it\r\n");
                    printf("S: send the Vol+ frame\r\n");
                    printf("L: loopback - send Vol+ and capture it on RC0\r\n");
                    printf("x: send any function code (2 hex digits)\r\n");
                    printf("n: frames per key press (now %u)\r\n", (unsigned int) repeatCount);
                    printf("[ ]: LED duty -/+ 1%%\r\n");
                    printf("< >: carrier frequency down/up\r\n");
                    printf("R: restore defaults (36.7 kHz, 10%%, 1 frame)\r\n");
                    printButtonMenu();
                    printf("-------------------------------------------------\r\n");
                    break;
                    
                    //--------------------------------------------
                    // Reply with "ok", used for PC to PIC test
                    //--------------------------------------------
                case 'o':
                    printf("o:	ok\r\n");
                    break;

                    //--------------------------------------------
                    // Reset the processor after clearing the terminal
                    //--------------------------------------------                      
                case 'Z':
                    for (i = 0; i < 40; i++) printf("\n");
                    RESET();
                    break;

                    //--------------------------------------------
                    // Clear the terminal
                    //--------------------------------------------                      
                case 'z':
                    for (i = 0; i < 40; i++) printf("\n");
                    break;
                    
                    //--------------------------------------------
                    // One burst as long as a Panasonic header mark
                    //--------------------------------------------
                case 'h':
                    LED_CARRIER_ON();
                    __delay_us(HDR_MARK_US);
                    LED_CARRIER_OFF();
                    printf("Sent one %u us burst\r\n", (unsigned int) HDR_MARK_US);
                    break;
                    
                    //--------------------------------------------
                    // One burst as long as a Panasonic bit mark
                    //--------------------------------------------
                case 'b':
                    LED_CARRIER_ON();
                    __delay_us(BIT_MARK_US);
                    LED_CARRIER_OFF();
                    printf("Sent one %u us burst\r\n", (unsigned int) BIT_MARK_US);
                    break;
                    
                    //--------------------------------------------
                    // Frame test case
                    //--------------------------------------------
                case 'F':
                    buildFrame(FN_VOL_UP);
                    printFrame();
                    break;
                    
                    //--------------------------------------------
                    // Volume Up test
                    //--------------------------------------------
                case 'S':
                    buildFrame(FN_VOL_UP);
                    transmitStart = true;
                    while (transmitStart == true);  // ISR clears after stop mark
                    printf("Sent ");
                    printFrame();
                    break;
                    
                    //--------------------------------------------
                    // Loopback test: send Vol+ and record what the IR receiver (RC0) sees while it is sent
                    //--------------------------------------------
                case 'L':
                    buildFrame(FN_VOL_UP);
                    transmitStart = true;
                    (void) irCapture();
                    while (transmitStart == true);
                    printf("Sent ");
                    printFrame();
                    printCapture();
                    printDecode(irDecode());
                    break;
                            
                    //--------------------------------------------
                    // Send any function code typed in hex
                    //--------------------------------------------
                case 'x':
                    sendCustomCode();
                    break;
                    
                    //--------------------------------------------
                    // How many frames each key press sends
                    //--------------------------------------------
                case 'n':
                    setRepeatCount();
                    break;

                    //--------------------------------------------
                    // LED duty -/+ 1% (watch the green power LED above 10%)
                    //--------------------------------------------
                case '[':
                    if (dutyPercent > 1) dutyPercent--;
                    carrierApply();
                    carrierPrint();
                    break;

                case ']':
                    if (dutyPercent < DUTY_PCT_MAX) dutyPercent++;
                    carrierApply();
                    carrierPrint();
                    break;

                    //--------------------------------------------
                    // Carrier frequency: bigger PR2 = longer period = lower frequency
                    //--------------------------------------------
                case '<':
                    if (carrierPR2 < PR2_MAX) carrierPR2++;
                    carrierApply();
                    carrierPrint();
                    break;

                case '>':
                    if (carrierPR2 > PR2_MIN) carrierPR2--;
                    carrierApply();
                    carrierPrint();
                    break;
                    
                    //--------------------------------------------
                    // Back to the defaults
                    //--------------------------------------------
                case 'R':
                    carrierPR2 = PR2_DEFAULT;
                    dutyPercent = DUTY_PCT_DEFAULT;
                    repeatCount = 1;
                    carrierApply();
                    carrierPrint();
                    printf("Frames per key press: %u\r\n", (unsigned int) repeatCount);
                    break;
                    
                    //--------------------------------------------
                    // Remote buttons, or a wrong key
                    //--------------------------------------------     
                default:
                    button = findButton(cmd);
                    if (button != NO_BUTTON) {
                        sendButton(button);
                    } else {
                        printf("Unknown key %c\r\n", cmd);
                    }
                    break;
            }
        }
             
    }
    
}

//--------------------------------------------------------------------
// Load PR2 and work out the 10-bit duty value for dutyPercent.
// Leaves the LED off.
//--------------------------------------------------------------------
void carrierApply(void) {
    
    uint16_t periodCounts = 4 * ((uint16_t) carrierPR2 + 1); // duty units in one full period
    
    ledOnDuty = (uint16_t) (((uint32_t) periodCounts * dutyPercent + 50) / 100);
    TMR2_PeriodSet(carrierPR2);
    ECCP2_LoadDutyValue(LED_OFF);
    
}

//--------------------------------------------------------------------
// Print the carrier settings: period = (PR2+1)*0.25 us, f = 4 MHz/(PR2+1)
//--------------------------------------------------------------------
void carrierPrint(void) {
    
    uint16_t periodHundrethsUs = ((uint16_t) carrierPR2 + 1) * 25;
    uint32_t freqHz = 4000000UL / ((uint32_t) carrierPR2 + 1);
    
    printf("Carrier: PR2 = %u, period = %u.%02u us, frequency = %lu Hz\r\n", 
            (unsigned int) carrierPR2, 
            (unsigned int) (periodHundrethsUs / 100), 
            (unsigned int) (periodHundrethsUs % 100), 
            (unsigned long) freqHz);
    
    printf("LED duty: %u%% (ECCP2 duty value %u of %u)\r\n", 
            (unsigned int) dutyPercent, 
            (unsigned int) ledOnDuty, 
            (unsigned int) (4 * ((uint16_t) carrierPR2 + 1)));
    
}

//--------------------------------------------------------------------
// Fill txFrame for one button: manufacturer, device, function, checksum
//--------------------------------------------------------------------
void buildFrame(uint8_t function) {
    txFrame[0] = PANA_OEM1;
    txFrame[1] = PANA_OEM2;
    txFrame[2] = PANA_DEVICE;
    txFrame[3] = PANA_SUBDEVICE;
    txFrame[4] = function;
    txFrame[5] = PANA_DEVICE ^ PANA_SUBDEVICE ^ function;
}

//--------------------------------------------------------------------
// Print txFrame in hex
//--------------------------------------------------------------------
void printFrame(void) {
    
    uint8_t i;
    
    printf("Frame:");
    for (i = 0; i < FRAME_BYTES; i++) {
        printf(" %02X", (unsigned int) txFrame[i]);
    }
    printf("\r\n");
}

//--------------------------------------------------------------------
// TMR1 ISR: sends txFrame as a Panasonic frame.
// txState is the interval that is running. Each overflow means it just
// ended, so set the LED for the next interval and load TMR1 to overflow
// when that one ends.
//--------------------------------------------------------------------
void myTMR1ISR(void) {
    
    static txState_t txState = TX_IDLE;
    static uint8_t byteIndex = 0;
    static uint8_t mask = 0b00000001;
    uint16_t nextCounts = IDLE_COUNTS;
    
    switch (txState) {
        
            //---------------------------------
            // Nothing sending: check every 1 ms for a new frame
            //---------------------------------
        case TX_IDLE:
            if (transmitStart == true) {
                LED_CARRIER_ON();
                nextCounts = HDR_MARK_COUNTS;
                txState = TX_HDR_MARK;
            }
            break;
            
            //---------------------------------
            // Header mark done -> header space
            //---------------------------------
        case TX_HDR_MARK:
            LED_CARRIER_OFF();
            nextCounts = HDR_SPACE_COUNTS;
            txState = TX_HDR_SPACE;
            break;
            
            //---------------------------------
            // Bit mark done -> space: short = 0, long = 1
            //---------------------------------
        case TX_BIT_MARK:
            LED_CARRIER_OFF();
            if ((txFrame[byteIndex] & mask) != 0) {
                nextCounts = ONE_SPACE_COUNTS;
            } else {
                nextCounts = ZERO_SPACE_COUNTS;
            }
            txState = TX_BIT_SPACE;
            break;
            
            //---------------------------------
            // Header space done -> first bit's mark
            //---------------------------------
        case TX_HDR_SPACE:
            byteIndex = 0;
            mask = 0b00000001;                      // LSB first
            LED_CARRIER_ON();
            nextCounts = BIT_MARK_COUNTS;
            txState = TX_BIT_MARK;
            break;
            
            //---------------------------------
            // Bit space done -> next bit's mark, or the stop mark after 48 bits
            //---------------------------------
        case TX_BIT_SPACE:
            mask = mask << 1;
            if (mask == 0) {
                mask = 0b00000001;
                byteIndex ++;
            }
            LED_CARRIER_ON();
            nextCounts = BIT_MARK_COUNTS;
            if (byteIndex < FRAME_BYTES) {
                txState = TX_BIT_MARK;
            } else {
                txState = TX_STOP_MARK;
                
            }
            break;
            
            //---------------------------------
            // Stop mark done -> frame finished
            //---------------------------------
        case TX_STOP_MARK:
            LED_CARRIER_OFF();
            transmitStart = false;
            txState = TX_IDLE;
            break;
            
            //---------------------------------
            // How did you get here?
            //---------------------------------
        default:
            LED_CARRIER_OFF();
            txState = TX_IDLE;
            break;
    }
    
    TMR1_CounterSet(0x10000 - nextCounts);
}

//--------------------------------------------------------------------
// Record how long RC0 stays low (mark) and high (space), edge to edge,
// until it has been quiet for 10 ms. Returns the number of intervals.
//--------------------------------------------------------------------
uint8_t irCapture(void) {
    
    uint8_t level;
    uint16_t now;
    uint16_t lastEdge;
    
    rxCount = 0;
    
    //Wait for RC0 to go low
    tmr3Clear();
    while (PORTCbits.RC0 == 1) {
        if (tmr3Read() > RX_START_TICKS) {
            return 0;
        }
    }
    
    tmr3Clear();
    lastEdge = 0;
    level = 0; //RC0 is low inside a mark
    
    while (rxCount < RX_MAX_INTERVALS) {
        now = tmr3Read();
        if (PORTCbits.RC0 != level) {   // the interval just ended
            rxIntervals[rxCount] = now - lastEdge;
            rxCount++;
            lastEdge = now;
            level = level ^ 1;
        } else if ((uint16_t) (now - lastEdge) > RX_END_TICKS) {
            break;    //quiet for 10 ms means frame over
        }
    }
    
    return rxCount;
}

//--------------------------------------------------------------------
// Print the captured intervals in us, 8 per line: M = mark, S = space
//--------------------------------------------------------------------
void printCapture(void) {
    
    uint8_t i;
    
    printf("Captured %u intervals (us):\r\n", (unsigned int) rxCount);
    for (i = 0; i < rxCount; i++) {
        if ((i & 1) == 0) {
            printf(" M%5u", (unsigned int) (rxIntervals[i] / RX_TICKS_PER_US));
        } else {
            printf(" S%5u", (unsigned int) (rxIntervals[i] / RX_TICKS_PER_US));
        }
        if ((i % 8) == 7) {
            printf("\r\n");
        }
    }
    
    printf("\r\n");
}

//--------------------------------------------------------------------
// Read TMR3 safely: if the high byte changed between reads (the low
// byte rolled over), read again.
//--------------------------------------------------------------------
uint16_t tmr3Read(void) {
    
    uint8_t hi;
    uint8_t lo;
    
    do {
        hi = TMR3H;
        lo = TMR3L;
    } while (hi != TMR3H);
    
    uint16_t tmr3Reg = ((uint16_t) hi << 8) | lo;
    return tmr3Reg;
}

//--------------------------------------------------------------------
// Restart TMR3 from 0
//--------------------------------------------------------------------
void tmr3Clear(void) {
    
    T3CONbits.TMR3ON = 0;
    TMR3H = 0;
    TMR3L = 0;
    T3CONbits.TMR3ON = 1;
}

//--------------------------------------------------------------------
// Turn the captured intervals back into 6 bytes and check the checksum.
// Interval 0 = header mark, 1 = header space, then each bit is a mark
// and a space, so bit n's space is interval 3 + 2n. Long space = 1.
//--------------------------------------------------------------------
decodeResult_t irDecode(void) {
    
    uint8_t i;
    uint8_t bit;
    
    if (rxCount < RX_FRAME_INTERVALS) {
        return DECODE_TOO_SHORT;
    }
    if (rxIntervals[0] < RX_HDR_MIN_TICKS) {
        return DECODE_NO_HEADER;
    }
    
    for (i = 0; i < FRAME_BYTES; i++) {
        rxFrame[i] = 0;
    }
    
    for (bit = 0; bit < FRAME_BITS; bit++) {
        if (rxIntervals[3 + 2 * bit] > RX_ONE_MIN_TICKS) {
            rxFrame[bit / 8] = rxFrame[bit / 8] | (uint8_t) (1 << (bit % 8));
        }
    }
    
    if (rxFrame[5] != (rxFrame[2] ^ rxFrame[3] ^ rxFrame[4])) {
        return DECODE_BAD_CHECKSUM;
    }
    
    return DECODE_OK;
}

//--------------------------------------------------------------------
// Print the decoded bytes and whether they match what was sent
//--------------------------------------------------------------------
void printDecode(decodeResult_t result) {
    
    uint8_t i;
    bool match = true;
    
    switch (result) {
        case DECODE_TOO_SHORT:
            printf("Decode failed, only %u intervals, a frame has 99\r\n", (unsigned int) rxCount);
            return;
        case DECODE_NO_HEADER:
            printf("Decode failed: first mark is too short to be a header\r\n");
            return;
        default:
            break;
    }
    
    printf("Decoded Frame:");
    for (i = 0; i < FRAME_BYTES; i++) {
        printf(" %02X", (unsigned int) rxFrame[i]);
        if (rxFrame[i] != txFrame[i]) {
            match = false;
        }
    }    
        
    if (result == DECODE_BAD_CHECKSUM) {   
        printf(" checksum BAD\r\n");
    } else {
        printf(" checksum OK\r\n");
    }
        
    if (match == true) {
        printf("Loopback PASS: received frame matches the sent frame\r\n");
    } else {
        printf("Loopback FAIL: received frame does not match the sent frame\r\n");
    }
}

//--------------------------------------------------------------------
// Look up a PuTTY key in remoteButtons. Returns its index, or NO_BUTTON.
//--------------------------------------------------------------------
uint8_t findButton(char key) {
    
    uint8_t i;
    
    for (i = 0; i < NUM_BUTTONS; i++) {
        if (remoteButtons[i].key == key) {
            return i;
        }
    }
    
    return NO_BUTTON;
}

//--------------------------------------------------------------------
// Send txFrame and wait for the ISR to finish it. Gives up after
// SEND_TIMEOUT_MS so a stuck ISR can't freeze the menu.
//--------------------------------------------------------------------
bool sendFrame(void) {
    
    uint8_t waitMs = 0;
    
    transmitStart = true;
    while (transmitStart == true) {
        __delay_ms(1);
        waitMs++;
        if (waitMs >= SEND_TIMEOUT_MS) {
            transmitStart = false;
            LED_CARRIER_OFF();
            return false;
        }
    }
    
    return true;
}

//--------------------------------------------------------------------
// Build and send one remote button, then print what was sent
//--------------------------------------------------------------------
void sendButton(uint8_t index) {
   
    /*
    buildFrame(remoteButtons[index].function);
    
    if (sendFrame() == true) {
        printf("%s ", remoteButtons[index].name);
        printFrame();
    } else {
        printf("%s send timed out - transmitter stuck?\r\n", remoteButtons[index].name);
    }
    */
    
    sendFunction(remoteButtons[index].function, remoteButtons[index].name);
    
}

//--------------------------------------------------------------------
// List the remote buttons and their keys
//--------------------------------------------------------------------
void printButtonMenu(void) {
    
    uint8_t i;
    
    printf("Remote buttons (EUR501450):\r\n");
    for (i = 0; i < NUM_BUTTONS; i++) {
        printf("  %c: %s\r\n", remoteButtons[i].key, remoteButtons[i].name);
    }
}

//--------------------------------------------------------------------
// Build one frame and send it repeatCount times, REPEAT_GAP_MS apart
//--------------------------------------------------------------------
void sendFunction(uint8_t function, const char *name) {
    
    uint8_t i;

    buildFrame(function);

    for (i = 0; i < repeatCount; i++) {
        if (i > 0) {
            __delay_ms(REPEAT_GAP_MS);
        }
        if (sendFrame() == false) {
            printf("%s send timed out - transmitter stuck?\r\n", name);
            return;
        }
    }

    printf("%s x%u ", name, (unsigned int) repeatCount);
    printFrame();
}

//--------------------------------------------------------------------
// Ask for a 2-digit hex function code and send it (for trying codes at the TV)
//--------------------------------------------------------------------
void sendCustomCode(void) {
    
    uint8_t high;
    uint8_t low;

    printf("Function code to send, 2 hex digits (e.g. 3D): ");
    high = hexValue(waitForKey());
    low = hexValue(waitForKey());
    printf("\r\n");

    if ((high == NOT_HEX) || (low == NOT_HEX)) {
        printf("Not a hex number, nothing sent\r\n");
        return;
    }

    sendFunction((uint8_t) ((high << 4) | low), "CUSTOM");
}

//--------------------------------------------------------------------
// Ask how many frames each key press sends (1 to REPEAT_MAX)
//--------------------------------------------------------------------
void setRepeatCount(void) {
    char c;

    printf("Frames per key press (1-%u): ", (unsigned int) REPEAT_MAX);
    c = waitForKey();
    printf("\r\n");

    if ((c >= '1') && (c <= '0' + REPEAT_MAX)) {
        repeatCount = (uint8_t) (c - '0');
        printf("Frames per key press: %u\r\n", (unsigned int) repeatCount);
    } else {
        printf("Must be 1-%u, still %u\r\n", (unsigned int) REPEAT_MAX, (unsigned int) repeatCount);
    }
}

//--------------------------------------------------------------------
// Convert one hex character to 0-15, or NOT_HEX
//--------------------------------------------------------------------
uint8_t hexValue(char c) {

    if ((c >= '0') && (c <= '9')) return (uint8_t) (c - '0');
    if ((c >= 'A') && (c <= 'F')) return (uint8_t) (c - 'A' + 10);
    if ((c >= 'a') && (c <= 'f')) return (uint8_t) (c - 'a' + 10);
    return NOT_HEX;
}

//--------------------------------------------------------------------
// Wait for one key from PuTTY, echo it, and return it
//--------------------------------------------------------------------
char waitForKey(void) {

    char c;

    while (EUSART1_IsRxReady() == false);
    c = (char) EUSART1_Read();
    printf("%c", c);
    return c;
}

//--------------------------------------------------------------------
// Respond when user presses button on board. buttons are active low
//--------------------------------------------------------------------
bool boardButtonPressed(boardButton_t button) {
    if (button == BOARD_TOP) {
        return (PORTAbits.RA2 == 0);
    } else {
        return (PORTAbits.RA3 == 0);
    }
}

//--------------------------------------------------------------------
// Send one frame, then keep sending (REPEAT_GAP_MS apart) for as long
// as the board button is held. A tap sends exactly one frame.
//--------------------------------------------------------------------
void sendWhileHeld(boardButton_t button, uint8_t function, const char *name) {

    uint16_t frames = 0;

    __delay_ms(DEBOUNCE_MS);                    // let the contacts stop bouncing
    if (boardButtonPressed(button) == false) {
        return;                                 // it was only a bounce
    }

    buildFrame(function);

    do {
        if (sendFrame() == false) {
            printf("%s send timed out - transmitter stuck?\r\n", name);
            return;
        }
        frames++;
        __delay_ms(REPEAT_GAP_MS);              // same spacing as a held remote
    } while (boardButtonPressed(button) == true);

    printf("%s x%u ", name, (unsigned int) frames);
    printFrame();

    __delay_ms(DEBOUNCE_MS);                    // ignore bounce on release
}