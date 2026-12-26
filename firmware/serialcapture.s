;--------------------------------------------------------
; Apple IIc MegaFlash Firmware
; Module: Serial Port Capture

                ;Only 2 bytes left in ROM1
                ;Move to ROM4 if ROM1 runs out of space
                .define HOMESEGMENT "ROM1"

                .setcpu "65c02"
                .segment HOMESEGMENT
                .reloc

                .include "buildflags.inc"
                .include "defines.inc"
                .include "macros.inc"

                
                ;
                ;Imports
                ;
                .import chkmegaflash,execute
                
                ;
                ;Exports
                ; 
                
                ;
                ; Constants Definitions
                ; The .inc file is shared with Control Panel Project
                ;                
                .include "../common/defines.inc"                
                
                
serout4         = $c255

;----------------------------------------------------
;Hook to serout3 (Bank 1,$C24F) to capture serial port output
;
;Input of serout3
;  A = char, X = $Cn  
                .segment "SEROUT3HOOK"
                .reloc
                ;The original code is
                ;C24F: jsr serout4  ($C255)
                ;C252: jmp swrts
                ;C255:
                ;
                jsr serout3hook         ;redirect to serout3hook
 
;---------------------------------------------------- 
; IIc/IIc+ calls serout3 to send character to serial port. This function hooks
; to serout3 to capture the character and send it to MegaFlash.
; All registers remain unchanged.
;
; A = char code, X=$Cn (slot 1 or slot 2)
;
; 1) This function check if MegaFlash exists. If not, jmp to the original
; implementation at $C255 (serout4).
; 2) If MegaFlash exists, send the char code and slot ($Cn) to MegaFlash
; with CMD_SERIAL_CAPTURE command
; 3) If MegaFlash is running older version of firmware, it does not know
; CMD_SERIAL_CAPTURE command and returns error. In this case, this routine
; jumps to serout4 to send the character to serial port as if nothing has happended.
; 4) If MegaFlash supports the new command, the protocol is that MegaFlash
; decide whether Apple sends the character out. MegaFlash returns error MFERR_SENDSSEROUT
; to tell Apple to send the character out. MegaFlash return no error if
; it does not want Apple to send the character.
; 
                .segment HOMESEGMENT
                .reloc
serout3hook:    
                ;check if MegaFlash exists
                pha                     ;save A
                jsr chkmegaflash        ;destroy A. ;c=0 if exist, =1 if not exist
                pla                     ;restore A. C and V flags not affected
                bcs mf_notexist
                
                ;Push A and X to parameter buffer
                stz cmdreg              ;Reset Buffer Pointers
                pha                     ;save A
                sta paramreg            ;Char code
                stx paramreg            ;Slot ($Cn)
                lda #WE_KEY             ;Write Enable Key
                sta paramreg

                lda #CMD_SERIAL_CAPTURE ;destroy A
                jsr execute             ;
                pla                     ;restore A. C and V flags not affected                
                bvs sendchar            ;Error means MegaFlash tells us to send the character to serial port

                ;don't send char to serial port
                rts
sendchar:
mf_notexist:    jmp serout4

     