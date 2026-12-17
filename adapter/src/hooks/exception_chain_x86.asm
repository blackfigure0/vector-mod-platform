.386
.model flat, C
option casemap:none
assume fs:nothing

.code

vector_set_exception_chain PROC
    mov eax, dword ptr [esp + 4]
    mov dword ptr fs:[0], eax
    ret
vector_set_exception_chain ENDP

END