# Bootstraping a running system on new SD card

Temporary scaffolding: delete this folder when an installer exists.

Needs: Linux host, the 9front VM with exposed and host mounted project folder, a card of 4 GB or more, serial console, USB Ethernet on the board and the same LAN as the VM.

# Structure

The READMEs and scripts are broken into folders designating where the commands are executed:

    vm      - 9front virtual machine
    host    - linux host
    board   - mango pi board

The extra build directory is there to host build artefacts from those scripts.

## Where each step runs

The overlay repo lives on the 9front VM. The Linux host sees it through a
FUSE (9P) mount of the VM's files, mounted as your user (not root):

    Example:

    # assuming VM has port 6666 forwarded

    VM: aux/listen1 -tv tcp!*!6666 /bin/exportfs -r /usr/glenda/9front-mangopi-overlay/

    HOST: 9pfs localhost -p 6666 ./mnt_9front_riscv_mangopi_overlay/

Also the vm is expected to have port 7777 forwarded for the root-expose.rc to share the root.proto and board to mount it.

- `vm/*.rc` run in the VM's shell, in this directory as seen by the VM.
- `host/*.sh` run on the host **inside the mounted copy of this directory**,
  with `sh host/<script>` (see below), and need the VM's build output
  (`build/kernel/9sun20i`), which appears there once `vm/build-kernel.rc` has
  run in the VM.
- `board/*.rc` run on the board, served by the VM (step 6).

If `host/stage-fat.sh` says the kernel is missing: the overlay is not mounted,
or the mount shows a stale listing. Run `vm/build-kernel.rc` in the VM, then
remount (or `ls build/kernel` on the host to refresh), and retry.

`sudo` cannot run scripts from the mount (root cannot read a FUSE mount);
run `sh host/<script>` as yourself, the scripts call `sudo` for the card.


# Installation steps

Verified from a blank card 2026-12-20. `<vm-ip>` is the host's LAN address (QEMU forward), `<board-ip>` the board's.

### 1. VM: build the kernel

    # from bootstrap-harness/provision

	vm/build-kernel.rc

### 2. VM: serve the root image (leave running, Del stops it)

    # from bootstrap-harness/provision

	vm/root-export.rc

### 3. HOST: make the card (erases it)

	# from bootstrap-harness/provision

	sh host/make-card.sh [DEV]
    # sudo umount /dev/sdb1
    # sh host/make-card.sh /dev/sdb

### 4. HOST: copy kernel and plan9.ini to the FAT partition

	# from bootstrap-harness/provision

	mkdir -p /tmp/9fat

	sudo mount -o uid=$(id -u),gid=$(id -g) [DEV] /tmp/9fat
    # sudo mount -o uid=$(id -u),gid=$(id -g) /dev/sdb1 /tmp/9fat

	sh host/stage-fat.sh /tmp/9fat
	sudo umount /tmp/9fat

### 5. BOARD: boot to the boot prompt, enter the shell, check the network

	!rc
	cat /net/ipifc/*/status

A LAN address (192.168.0.x) must be listed.

### 6. BOARD: mount the VM

	srv -n tcp!<vm-ip>!7777 vm
    # srv -n tcp!192.168.0.39!7777 vm
        
	mount -n /srv/vm /n/vm
	ls /n/vm/board

The list must include `cpurc.local`; if not, restart `vm/root-export.rc` (step 2).

### 7. BOARD: format the card (type yes)

	rc /n/vm/board/format.rc

### 8. BOARD: copy the root image (over an hour, silent until done)

	rc /n/vm/board/populate.rc

Wait for `populate: done` and `hjfs: sync`.

### 9. BOARD: write the machine key

	/n/vm/riscv64/bin/auth/wrkey

Answers: authid `glenda`, authdom `mangopi`, secstore key empty, a password (remember it), legacy p9sk1 `no`. The authid becomes the hostowner at the next boot: if it is not exactly `glenda`, the boot fails with `no such user`.
The `bad nvram des key`, `bad authentication id` and `bad authentication domain` lines before the prompts are normal on a blank card.

### 10. BOARD: check the owners

	ls -ld /n/fs/adm /n/fs/tmp /n/fs/cron /n/fs/usr/glenda /n/fs/sys/log
	ls /n/fs/adm
	echo sync >>/srv/hjfs.cmd

`adm` and `usr/glenda` owned by `glenda`; `/n/fs/adm` must not list `keys`.

### 11. BOARD: power-cycle, Enter at the boot prompt, make the user

	service=con rc /sys/lib/newuser </dev/null

`service=con` keeps the profile from starting rio on the display.

### 12. BOARD: set the password for remote login

	auth/changeuser glenda
	dd -if /adm/keys -bs 8 -count 1

Same password as step 9, `n` for Inferno/POP, Enter for the rest. The `dd` must print `AES KEYS`.

### 13. BOARD: unattended boot (keeps plan9.rescue.ini as the way back)

	dossrv
	mount -c /srv/dos /n/dos /dev/sdM0/dos
	cp /n/dos/plan9.ini /n/dos/plan9.rescue.ini
	echo 'nobootprompt=local!/dev/sdM0/fs' >>/n/dos/plan9.ini
	unmount /n/dos
	echo sync >>/srv/hjfs.cmd

Wait for `hjfs: sync`, then power-cycle. It boots to `%` with no questions.

### 14. BOARD: check the clock

	date
	ps | grep timesync

`date` is right, one `timesync`.

### 15. HOST: log in remotely

	drawterm -h <board-ip> -a <board-ip> -u glenda
    # drawterm -h 192.168.0.29 -a 192.168.0.29 -u glenda

To get rio on the display, delete `norio=1` from `plan9.ini`.

### 16. BOARD: check the toolchain

	cd /tmp
	echo '#include <u.h>' >hello.c
	echo '#include <libc.h>' >>hello.c
	echo 'void main(void){ print("hello\n"); exits(0); }' >>hello.c
	jc hello.c
	jl -o hello hello.j
	./hello

It must print `hello`. This proves the compiler, linker, headers and libraries are on the board. `git/clone` is checked with the first repository.

Rescue: card in a PC, copy `plan9.rescue.ini` over `plan9.ini`.
