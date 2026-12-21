\# Panasonic IR Remote



PIC18F25K22 firmware designed to control a Panasonic CT-20G7DF television using commands corresponding to the EUR501450 remote.



Written in C using MPLAB X, the XC8 compiler, and MCC-generated peripheral drivers.



\## Features



\- Power, mute, input selection, volume, and channel controls

\- Numeric keypad, Action menu, Recall, and R-Tune commands

\- Serial terminal interface

\- Physical volume buttons with hold-to-repeat support

\- Adjustable IR carrier frequency, duty cycle, and frame repeat count

\- IR loopback capture with frame decoding and checksum verification



\## Hardware



The firmware targets a PIC18F25K22 running at 64 MHz using the internal 16 MHz oscillator and 4x PLL.



| Connection | PIC pin | Purpose |

|---|---|---|

| IR transmitter circuit | RC1 / ECCP2 | Modulated IR output |

| IR receiver output | RC0 | Active-low loopback input |

| Top pushbutton | RA2 | Volume up |

| Bottom pushbutton | RA3 | Volume down |



The pushbuttons use 10 kΩ pull-ups and connect to ground when pressed.



On the original development board, enable the IR\_TX and 5V jumpers. No RC0-to-RB7 jumper is required. Jumper names are specific to that board.



\## Build and Run



1\. Install MPLAB X IDE and the MPLAB XC8 compiler.

2\. Open this repository as an existing MPLAB X project.

3\. Confirm the target device is PIC18F25K22 and select your installed compiler and programmer.

4\. Build the project and program the board.

5\. Connect a serial terminal, such as PuTTY, using settings matching the project's EUSART1 configuration.

6\. Press `?` to display the command menu.



Generated peripheral source files are included in `mcc\_generated\_files/`. The MCC configuration is stored in `panasonicCTRemote.mc3`.



\## Remote Controls



Commands are case-sensitive.



| Key | Function |

|---|---|

| `p` | Power |

| `m` | Mute |

| `v` | TV/Video |

| `d` / `a` | Volume up / down |

| `w` / `s` | Channel up / down |

| `e` | Action menu |

| `0`–`9` | Numeric keypad |

| `r` | R-Tune |

| `i` | Recall |



Hold either physical pushbutton to repeatedly send its volume command.



\## Diagnostics and Tuning



| Key | Function |

|---|---|

| `?` | Show help |

| `o` | Check serial communication |

| `F` | Build and print a Volume Up frame |

| `S` | Transmit one Volume Up frame |

| `L` | Transmit and capture Volume Up for loopback verification |

| `h` / `b` | Send a header-length / bit-length carrier burst |

| `x` | Enter a two-digit hexadecimal function code |

| `n` | Set 1–5 frames per remote command |

| `\[` / `]` | Decrease / increase duty cycle |

| `<` / `>` | Decrease / increase carrier frequency |

| `R` | Restore transmission defaults |

| `z` | Clear terminal display using blank lines |

| `Z` | Reset the processor |



Default transmission settings are approximately 36.7 kHz, 10% duty cycle, and one frame per command.



\## Implementation



Timer2 and ECCP2 generate the IR carrier. A Timer1 interrupt state machine controls the transmission timing. Timer3 measures the receiver's pulse intervals during loopback testing.



Each transmitted frame contains six bytes, sent least-significant bit first within each byte. The last byte is an XOR checksum of the device, subdevice, and function bytes.



Loopback checks whether the captured frame matches the transmitted frame; it does not confirm that the television accepted the command.



\## Author



Joseph Steidel



\## Third-Party Notices



Microchip copyright and license notices are retained in the source files. Refer to those notices for applicable usage restrictions.

