# Host (Linux) side provisioning scripts

Execute on linux.

## Provided scripts

### make-card.sh

    make-card.sh DEV

    # sh host/make-card.sh /dev/sdb

Sets up u-boot + partition table + FAT32 (3.5 GiB layout). Refuses non-removable devices unless FORCE=1; you retype DEV.

## stage-fat.sh

    stage-fat.sh [DIR]
    
    # sudo mount -o uid=$(id -u),gid=$(id -g) /dev/sdb1 /tmp/9fat
    # sh host/stage-fat.sh /tmp/9fat
    # sudo umount /tmp/9fat

Requires build/kernel/9sun20i, gathers kernel + boot.scr + plan9.ini in /tmp/9fat-stage, copies to DIR.


## Notes

Layout: p1 FAT32 sectors 16384+262144 (128 MiB), p2 type 0x39 278528+7061504.
