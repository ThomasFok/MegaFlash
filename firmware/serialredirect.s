;--------------------------------------------------------
; Apple IIc MegaFlash Firmware
; Module: Serial Port Capture

                .define HOMESEGMENT "ROM5"

                .setcpu "65c02"
                .segment HOMESEGMENT
                .reloc

                .include "buildflags.inc"
                .include "defines.inc"
                .include "macros.inc"

                
                ;
                ;Imports
                ;
                .import chkmegaflash,execute,writewekey
                
                ;
                ;Exports
                ; 
                
                ;
                ; Constants Definitions
                ; The .inc file is shared with Control Panel Project
                ;                
                .include "../common/defines.inc"                
                
                
serout4         = $c255
xrder2          = $c2c9

;----------------------------------------------------
;Hook to serout3 (Bank 1,$C24F) to redirect serial port output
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
; IIc/IIc+ calls serout3 to send a character to serial port. This function hooks
; to serout3 to capture the character and send it to MegaFlash.
; All registers remain unchanged.
;
; A = char code, X=$Cn (slot 1 or slot 2)
;
; 1) This function checks if MegaFlash exists. If not, jmp to the original
; implementation at $C255 (serout4).
; 2) If MegaFlash exists, send the char code and slot ($Cn) to MegaFlash
; with CMD_SEROUT_REDIRECT command
; 3) If MegaFlash is running older version of firmware, it does not know the
; CMD_SEROUT_REDIRECT command and returns error. In this case, this routine
; jumps to serout4 to send the character to serial port as if nothing has happended.
; 4) If MegaFlash supports the new command, the protocol is that MegaFlash
; decides whether Apple sends the character out. MegaFlash returns error MFERR_ERRORASFLAG
; to tell Apple to send the character out. MegaFlash returns no error if
; it does not want Apple to send the character.
; 
                .segment HOMESEGMENT
                .reloc
serout3hook:    
                ;check if MegaFlash exists
                pha                     ;save A
                jsr chkmegaflash        ;destroy A. ;c=0 if exist, =1 if not exist
                pla                     ;restore A. C and V flags not affected
                bcs @no_mf              ;Carry Set if not exist
                
                ;Write character code (A) to parameter buffer
                stz cmdreg              ;Reset Buffer Pointers
                pha                     ;save A
                sta paramreg            ;Char code
                
                ;Write Slot number (X) and WE_KEY to parameter buffer
                jsr wr_slot_wekey
                
                lda #CMD_SEROUT_REDIRECT;destroy A
                jsr execute
                pla                     ;restore A. C and V flags not affected                
                bvs @useorgimpl         ;V Flag set if error. Error means MegaFlash tells us to send the character to serial port

                ;don't send char to Apple serial port
                rts

@useorgimpl:
@no_mf:         jmp serout4             ;jmp to original implementation

;----------------------------------------------------
;Common subroutine of serout3hook and xrdserhook
;Write slot number (X) and Write Enable Key to parameter buffer
;
wr_slot_wekey:  stx paramreg            ;Slot Number
                lda #WE_KEY             ;Write Enable Key
                sta paramreg
                rts


;----------------------------------------------------
;Hook to xrdser (Bank 1,$C2C3) to redirect serial port input
;
;Input of xrdser
;  X = $Cn
;
;Output of xrdser
; Carry flag set indicates the returned data is valid.
; A = Received Character
; 
                .segment "XRDSERHOOK"
                .reloc
                ;The original code is
                ;C2C3: jsr xrder2  ($C2C9)
                ;C2C6: jmp swrts
                ;C2C9:
                ;                
                jsr xrdserhook          ;redirect to xrdserhook
                
;----------------------------------------------------
;IIc/IIc+ calls xrder to read a character from serial port. 
;This function hooks to xrder to redirect the input from
;MegaFlash. The handling of error is same as serout3hook.
;                 
; X and Y registers are preserved.
;
                .segment HOMESEGMENT
                .reloc
xrdserhook:     jsr chkmegaflash
                bcs @no_mf              ;Carry Set if not exist

                stz cmdreg
                ;Write Slot number (X) and WE_KEY to parameter buffer
                jsr wr_slot_wekey

                lda #CMD_SERIN_REDIRECT
                jsr execute
                bvs @useorgimpl         ;V Flag set if error.

                lda paramreg            ;Read Character Available Flag (MSB)
                asl                     ;Move MSB to Carry Flag
                lda paramreg            ;Load Received Character
                rts
                
@useorgimpl:
@no_mf:         jmp xrder2              ;jmp to original implementation     

