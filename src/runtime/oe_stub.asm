EXTERN g_oeOrig:QWORD
EXTERN g_oeForce:DWORD
EXTERN g_oeQueries:QWORD
EXTERN g_oeForcedOff:QWORD
EXTERN g_oeInflight:DWORD

.code
OverlaysEnabled_stub PROC
    lock inc dword ptr [g_oeInflight]
    lock inc qword ptr [g_oeQueries]
    call    qword ptr [g_oeOrig]
    cmp     dword ptr [g_oeForce], 0
    je      done
    test    al, al
    je      no
    lock inc qword ptr [g_oeForcedOff]
no:
    xor     eax, eax
done:
    lock dec dword ptr [g_oeInflight]
    ret
OverlaysEnabled_stub ENDP
END
