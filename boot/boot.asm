; ============================================================
; MiniOS v0.2 — 第一阶段引导（512 字节）
; 上电后 BIOS 把这 512 字节加载到 0x7C00 执行。
; 任务：从磁盘把第二阶段读进内存，然后跳过去。
; ============================================================

[org 0x7C00]
[bits 16]

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00

    mov [bootdrv], dl            ; 记住 BIOS 告诉我们的启动盘号
    ; v1.64：盘号也留一份在信箱 0x5818，救援内核要靠它找盘
    mov dword [0x5818], 0
    mov byte [0x5818], dl

    mov si, msg_loading
    call print16

    ; --- 从磁盘读 144 个扇区（第二阶段 + C 内核）到 0x8000 ---
    ; 坑：48 扇区只盖到 0xE000，而内核 24305 字节排到 0xE147——
    ; 尾部（int80_stub）没进内存，一调用就 #UD（实测踩过）。
    ; 64 扇区盖到 0x10000；v1.3 加 DNS 后内核 36593 字节，提到 72
    ; 扇区盖到 0x11000；v1.5 加双网卡 NAT 后内核 40689 字节，提到 80
    ; 扇区盖到 0x12000；v1.7 加鼠标+桌面，提到 96 扇区盖到 0x14000。
    ; v1.8 加中文字库+SHA-256+用户，内核 57113 字节，提到 128 扇区。
    ; v1.10 加 TCP+web，内核 69401 字节排到 0x18F19，共要 144 扇区。
    ; v1.11 加拼音词组+拖窗+聊天+浏览器链接，内核 77657 字节排到
    ; 0x1B119，提到 160 扇区盖到 0x1C000。
    ; --- LBA 扩展读（AH=42h）：第二阶段 + C 内核共 160 扇区 ---
    ; 坑1：CHS 一把读完 144 扇区 BIOS 不干（实测 DISK READ ERROR）。
    ; 坑2：AH=42h 一把读 128 扇区（64KB，跨 64K 边界）BIOS 转圈卡死。
    ; 所以按 64 扇区（32KB）一段拆三回，段地址对齐不跨界。
    ; v1.10：内核 69401 字节排到 0x19119，共要 144 扇区。
    mov word [dap_count], 64
    mov word [dap_seg], 0x0000
    mov word [dap_off], 0x8000       ; 线性 0x08000-0x0FFFF
    mov dword [dap_lba], 1
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    mov word [dap_seg], 0x1000
    mov word [dap_off], 0x0000       ; 线性 0x10000-0x17FFF
    mov dword [dap_lba], 65
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    mov word [dap_count], 64
    mov word [dap_seg], 0x1800
    mov word [dap_off], 0x0000       ; 线性 0x18000-0x1FFFF（v1.15 内核 86KB，160 扇区不够了）
    mov dword [dap_lba], 129
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    ; v1.18：内核 98330 字节排到 0x201F9，192 扇区（盖到 0x20000）差一截——
    ; 尾部没进内存，stage2 一跳就卡死（实测踩过）。补第四段到 0x28000。
    mov word [dap_seg], 0x2000
    mov word [dap_off], 0x0000       ; 线性 0x20000-0x27FFF
    mov dword [dap_lba], 193
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    ; v1.33：加 POST 后内核 131140 字节排到 0x28214，256 扇区（盖到
    ; 0x28000）又差一截——v1.18 的坑第三回。补第五段到 0x30000
    ; （内核长到 229KB 之前都够用）。
    mov word [dap_seg], 0x2800
    mov word [dap_off], 0x0000       ; 线性 0x28000-0x2FFFF
    mov dword [dap_lba], 257
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    ; v1.42：内核 168036 字节排到 0x312C4，320 扇区（盖到 0x30000）又差
    ; 4.6KB——v1.18/v1.33 的坑第四回。补第六段到 0x38000
    ; （0x38000-0x8200 = 196KB，内核长到 196KB 之前都够用）。
    ; v1.73：内核长高（系统调用表对齐真 Linux），装载镜像上限从
    ; 0x39400 扩到 0x3D000（内核页表区从 0x3A000 挪到 0x3D000~0x40000）。
    ; 引导扇区 512 字节装不下一段一段的手写块了，第六段起改查表循环：
    ; 第六段 LBA 321~384 → 0x30000~0x37FFF；第七、八段（各 5 扇区）
    ; LBA 385~394 → 0x38000~0x393FF；第九、十段（各 15 扇区）
    ; LBA 395~424 → 0x39400~0x3CFFF。内核尾之后的多余字节进 BSS，
    ; 无害；封印（LBA 440）、账本（450）、app3（460）都不在装载范围。
    ; v1.89.36：内核长高（AP 装内核 GDT+TSS + [ts] 审计修正），装载
    ; 上限从 0x3D000 扩到 0x3E000（内核页表区从 0x3D000~0x40000 挪到
    ; 0x3E000~0x41000，0x40000 以上空闲、AP 蹦床 0x7000/字体 0x5000/
    ; 页目录 0x3000 均不冲突）。第十一段 LBA 425~432 → 0x3D000~0x3DFFF；
    ; 0x3E000 满载时内核尾 LBA 433 仍 < 封印 440。
    mov si, blk_tab
.blk_loop:
    mov ax, [si]                     ; count
    mov [dap_count], ax
    mov ax, [si+2]                   ; seg
    mov [dap_seg], ax
    mov ax, [si+4]                   ; off
    mov [dap_off], ax
    mov ax, [si+6]                   ; lba 低 16 位
    mov [dap_lba], ax
    mov word [dap_lba+2], 0
    push si
    mov si, dap
    mov ah, 0x42
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    pop si
    add si, 8
    cmp si, blk_end
    jb .blk_loop

    jmp 0x0000:0x8000            ; 交给第二阶段

; v1.73：装载段参数表（count, seg, off, lba）——内核尾之后的
; 扇区（封印/账本/app3）一律不装，别把盘上别的字节灌进内存。
blk_tab:
    dw 64, 0x3000, 0x0000, 321       ; 0x30000-0x37FFF
    dw 5,  0x3800, 0x0000, 385       ; 0x38000-0x389FF
    dw 5,  0x3800, 0x0A00, 390       ; 0x38A00-0x393FF
    dw 15, 0x3800, 0x1400, 395       ; 0x39400-0x3B1FF
    dw 15, 0x3800, 0x3200, 410       ; 0x3B200-0x3CFFF
    dw 8,  0x3D00, 0x0000, 425       ; v1.89.36：0x3D000-0x3DFFF
    ; V0.37（灵光重写）：内核长到 227578 字节（LBA 9..453），旧装载上限
    ; 0x3E000 盖不住尾部 10KB——stage2 体检必挂（实测 KERNEL IMAGE BROKEN，
    ; 屏幕停在修复模式倒计时）。三张细页表让位挪去 0x60000，装载上限抬到
    ; 0x48000：LBA 1..512 全进 RAM。磁盘侧内核尾最高 LBA 511，XDFS 超级块
    ; （512）不受影响；账本让位挪去 LBA 8（stage2 垫区，见 stage2.asm）。
    dw 16, 0x3E00, 0x0000, 433       ; V0.37：0x3E000-0x3FFFF
    dw 64, 0x4000, 0x0000, 449       ; V0.37：0x40000-0x47FFF
    ; V0.39（灵光重写）：XDFS 超级块/Inode 从 LBA 512/513 挪到 638/639
    ; （514~639 空档末端，数据区 [640,2880) 不动），装载表随之扩到
    ; LBA 1..638 → 0x8000..0x57BFF（细页表 0x60000 之前，余量 9KB）。
    ; build.sh 关卡抬到 322048（磁盘侧 LBA 9..637 = 629 扇区）。
    dw 64, 0x4800, 0x0000, 513       ; V0.39：0x48000-0x4FFFF
    dw 62, 0x5000, 0x0000, 577       ; V0.39：0x50000-0x57BFF
    ; V0.45（灵光重写）：XDFS 超级块/Inode 再挪 LBA 1278/1279（盘上
    ; 格式 v7，旧镜像首访自动重格式化），磁盘侧内核区扩到 LBA 9..1277；
    ; 三张细页表让位挪去 0x9C000/0x9D000/0x9E000（EBDA 0x9FC00 之前），
    ; 装载表随之铺到 LBA 1184 → 0x9BFFF。build.sh 关卡抬到 602112
    ; （RAM 侧 0x9000..0x9BFFF = 1176 扇区，比磁盘侧 1269 扇区先到顶）。
    dw 64, 0x57C0, 0x0000, 639       ; V0.45：0x57C00-0x5FBFF
    dw 64, 0x5FC0, 0x0000, 703       ; V0.45：0x5FC00-0x67BFF
    dw 64, 0x67C0, 0x0000, 767       ; V0.45：0x67C00-0x6FBFF
    dw 64, 0x6FC0, 0x0000, 831       ; V0.45：0x6FC00-0x77BFF
    dw 64, 0x77C0, 0x0000, 895       ; V0.45：0x77C00-0x7FBFF
    dw 64, 0x7FC0, 0x0000, 959       ; V0.45：0x7FC00-0x87BFF
    dw 64, 0x87C0, 0x0000, 1023      ; V0.45：0x87C00-0x8FBFF
    dw 64, 0x8FC0, 0x0000, 1087      ; V0.45：0x8FC00-0x97BFF
    dw 34, 0x97C0, 0x0000, 1151      ; V0.45：0x97C00-0x9BFFF
blk_end:

disk_fail:
    ; v1.64：报原因——哪一段没读出来，打在屏幕上（512 字节装不下
    ; 更多，BIOS 错误码让位；LBA 定位到段就够查了）
    mov si, msg_diskerr
    call print16
    mov eax, [dap_lba]
    call print_hex32
    mov si, msg_crlf
    call print16
.hang:
    hlt
    jmp .hang

; ---- v1.64：十六进制打印（实模式文字口，8 位） ----
print_hex32:
    mov ecx, 8
.ph32:
    rol eax, 4
    push eax
    and al, 0x0F
    cmp al, 10
    jb .dig32
    add al, 'A'-10
    jmp .emit32
.dig32:
    add al, '0'
.emit32:
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    pop eax
    loop .ph32
    ret

print16:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    jmp print16
.done:
    ret

msg_loading db 'MiniOS: loading stage 2...', 0x0D, 0x0A, 0
msg_diskerr db 'DISK READ ERROR at LBA=', 0
msg_crlf    db 0x0D, 0x0A, 0

bootdrv db 0

; LBA 扩展读的「地址包」：大小/数量/偏移/段/起始 LBA
dap:    dw 0x10               ; 包大小
dap_count: dw 0               ; 扇区数（运行时填）
dap_off:  dw 0                ; 缓冲偏移
dap_seg:  dw 0                ; 缓冲段
dap_lba:  dq 0                ; 起始 LBA

times 510 - ($ - $$) db 0
dw 0xAA55
