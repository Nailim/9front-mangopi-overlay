# VM (Plan9) side provisioning scripts

Execute on 9front.

## build-kernel.rc

    build-kernel.rc

Fresh tests + clean kernel build with the tests in the boot image (TESTS=1) -> ../build/kernel/9sun20i. Needs the overlay bound (bind.rc).


## root-export.rc

    root-export.rc

Read-only, UNAUTHENTICATED export of root.proto's sources and ../board on tcp 7777 until Del. Trusted LAN only. Stop any other export on that port first.

## root.proto

What is copied onto the card's root.
