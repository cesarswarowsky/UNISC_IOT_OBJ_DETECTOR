.section .rodata
.balign 128
.global detector_model
detector_model:
.incbin ".pio/20class.kmodel"
.balign 128
.global face_model
face_model:
.incbin ".pio/facedetect.kmodel"
