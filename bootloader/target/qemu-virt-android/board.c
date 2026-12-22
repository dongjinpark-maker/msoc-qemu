/*
 * Board services for the QEMU "virt" machine as Cuttlefish configures it.
 * See include/target/board.h.
 */
#include <target/board.h>

#include <arch/arm64.h>
#include <lk/err.h>
#include <dev/bus/pci.h>
#include <dev/power/psci.h>
#include <lib/minip.h>
#include <lib/minip/netif.h>
#include <libfdt.h>
#include <lk/init.h>
#include <lib/version.h>
#include <part.h>
#include <platform.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if WITH_DEV_UFS
#include <dev/ufs.h>
#endif

/*
 * PSCI conduit. With EL3 firmware (TF-A) below LK and no EL2 on the machine, LK is entered at
 * EL1 and has to reach the firmware with SMC; LK's own choice would be HVC. The firmware
 * states the conduit in the device tree's psci node. Runs before LK's first PSCI call.
 */
static void board_psci_conduit(uint level) {
    const void *fdt = get_fdt();
    int node;

    if (!fdt || fdt_check_header(fdt)) {
        return;
    }
    node = fdt_node_offset_by_compatible(fdt, -1, "arm,psci-1.0");
    if (node < 0) {
        node = fdt_node_offset_by_compatible(fdt, -1, "arm,psci-0.2");
    }
    if (node >= 0) {
        const char *method = fdt_getprop(fdt, node, "method", NULL);

        psci_set_conduit_smc(method && strcmp(method, "smc") == 0);
    }
}

LK_INIT_HOOK(board_psci_conduit, board_psci_conduit, LK_INIT_LEVEL_PLATFORM_EARLY - 1);

#define BOARD_CMDLINE_MAX    1024

int exynos_key_check(void) {
    return KEY_NOT_DETECT;
}

int chk_smpl_wtsr(void) {
    return 0;
}

int get_lock_state(void) {
    /* No RPMB or secure storage yet: the device is always unlocked. */
    return 0;
}

int set_lock_state(int locked) {
    /* Nowhere to keep it. */
    return -1;
}

const char *board_bootloader_version(void) {
    static char version[64];

    if (!version[0]) {
        snprintf(version, sizeof(version), "LK-%s", lk_version.buildid);
    }
    return version;
}

const char *board_product_name(void) {
    /* fastboot compares this with the "board" requirement of the images it flashes */
    return "vsoc_arm64_only";
}

void board_boot_reason(char *buf, size_t len) {
    /* PSCI SYSTEM_RESET does not record a reset cause. */
    strlcpy(buf, "reboot", len);
}

const void *board_base_dtb(void) {
    return get_fdt();
}

/* First address of a node's "reg" on a bus with two address cells (both machines' root bus). */
static bool fdt_node_address(const void *fdt, int node, uint64_t *addr) {
    int len;
    const fdt32_t *reg = (node >= 0) ? fdt_getprop(fdt, node, "reg", &len) : NULL;

    if (!reg || len < 8) {
        return false;
    }
    *addr = ((uint64_t)fdt32_to_cpu(reg[0]) << 32) | fdt32_to_cpu(reg[1]);
    return true;
}

/* Address of the console UART: the node /chosen/stdout-path names. */
static bool board_console_uart(uint64_t *addr) {
    const void *fdt = get_fdt();
    char path[64];
    int chosen, len;
    const char *out;

    if (!fdt || fdt_check_header(fdt) || (chosen = fdt_path_offset(fdt, "/chosen")) < 0 ||
        !(out = fdt_getprop(fdt, chosen, "stdout-path", &len))) {
        return false;
    }
    strlcpy(path, out, sizeof(path));
    if (strchr(path, ':')) {
        *strchr(path, ':') = '\0';     /* "path:115200n8" */
    }
    return fdt_node_address(fdt, fdt_path_offset(fdt, path), addr);
}

/*
 * The environment written by Cuttlefish names the UART of QEMU's virt machine in
 * "earlycon=pl011,mmio32,<address>". Put the address of this machine's console there.
 */
static void board_fix_earlycon(char *buf, size_t len) {
    static const char key[] = "earlycon=pl011,mmio32,";
    char fixed[BOARD_CMDLINE_MAX];
    char *old = strstr(buf, key);
    uint64_t uart;

    if (!old || !board_console_uart(&uart)) {
        return;
    }

    char *rest = strchr(old, ' ');

    snprintf(fixed, sizeof(fixed), "%.*s%s0x%llx%s", (int)(old - buf), buf, key,
             (unsigned long long)uart, rest ? rest : "");
    strlcpy(buf, fixed, len);
}

/*
 * Nodes for Trusty's Linux driver with the FF-A transport, in the layout the driver
 * documents (trusty.c) and Trusty's own QEMU firmware generates:
 *
 *   trusty-ffa   { compatible = "android,trusty-ffa-v1";
 *     trusty-core  { compatible = "android,trusty-core-v1";
 *       log    { compatible = "android,trusty-log-v1"; };
 *       virtio { compatible = "android,trusty-virtio-v1"; };
 *     };
 *   };
 *
 * No interrupt node: under an SPMC Trusty has no interrupts of the normal world's GIC; it
 * asks for the CPU through the schedule receiver interrupt of the FF-A driver.
 */
int board_fixup_fdt(void *fdt) {
#if MSOC_TRUSTY_FFA
    static const struct {
        int parent; /* index into this table, -1 for the root */
        const char *name;
        const char *compatible;
    } nodes[] = {
            {-1, "trusty-ffa", "android,trusty-ffa-v1"},
            {0, "trusty-core", "android,trusty-core-v1"},
            {1, "log", "android,trusty-log-v1"},
            {1, "virtio", "android,trusty-virtio-v1"},
    };
    int offs[countof(nodes)];

    if (fdt_path_offset(fdt, "/trusty-ffa") >= 0) {
        return 0;
    }
    for (size_t i = 0; i < countof(nodes); i++) {
        /* a new subnode moves what follows it; parents are before their children and stay */
        int parent = nodes[i].parent < 0 ? 0 : offs[nodes[i].parent];
        int ret;

        offs[i] = fdt_add_subnode(fdt, parent, nodes[i].name);
        if (offs[i] < 0) {
            return offs[i];
        }
        ret = fdt_setprop_string(fdt, offs[i], "compatible", nodes[i].compatible);
        if (ret) {
            return ret;
        }
    }
    printf("fdt: added the nodes of Trusty's driver (trusty-ffa)\n");
#endif
    return 0;
}

/*
 * uboot_env holds a U-Boot environment: a 4 byte CRC, then "name=value" strings each ending
 * in NUL. Cuttlefish writes the console arguments into the uenvcmd script as
 *     setenv bootargs "$cbootargs console=hvc0 earlycon=..." && ...
 * Take the words between the quotes and drop the U-Boot variable.
 */
void board_extra_cmdline(char *buf, size_t len) {
    static const char fallback[] = "console=hvc0 earlycon=pl011,mmio32,0";
    static const char marker[] = "setenv bootargs \"";
    void *part = part_get("uboot_env");
    char *env = NULL;

    strlcpy(buf, fallback, len);

    if (!part) {
        return;
    }

    const size_t size = part_get_size_in_bytes(part);
    env = malloc(size + 1);
    if (!env || part_read(part, env)) {
        goto out;
    }
    env[size] = '\0';

    for (size_t pos = 4; pos < size && env[pos]; pos += strlen(env + pos) + 1) {
        const char *args = strstr(env + pos, marker);

        if (strncmp(env + pos, "uenvcmd=", 8) != 0 || !args) {
            continue;
        }
        args += sizeof(marker) - 1;

        const char *end = strchr(args, '"');
        size_t out = 0;

        if (!end) {
            break;
        }
        while (args < end && out + 1 < len) {
            if (*args == '$') {                         /* $cbootargs and the like */
                while (args < end && *args != ' ') {
                    args++;
                }
                continue;
            }
            if (*args == ' ' && (out == 0 || buf[out - 1] == ' ')) {
                args++;                                 /* collapse spaces */
                continue;
            }
            buf[out++] = *args++;
        }
        while (out > 0 && buf[out - 1] == ' ') {
            out--;
        }
        buf[out] = '\0';
        break;
    }

out:
    free(env);
    board_fix_earlycon(buf, len);

    /*
     * With the kernel at EL2 and "kvm-arm.mode=protected" (in the boot image's command line)
     * pKVM takes EL2 for itself during boot. Modules that are part of the hypervisor setup
     * have to be loaded before that; the kernel loads the ones named here from the ramdisk
     * (kvm-arm.protected_modules, arch/arm64/kvm/pkvm.c). The vendor ramdisk of this device
     * lists one: its IOMMU driver for pKVM. Loaded later, by init, it faults on hypervisor
     * memory and the kernel panics.
     */
    if (board_kernel_at_el2()) {
        strlcat(buf, " kvm-arm.protected_modules=pkvm_iommu_temp", len);
    }
}

/*
 * androidboot.boot_devices tells Android under which platform device its disks hang: the UFS
 * controller ("<address>.ufs") or, for virtio disks, the PCIe host bridge ("<address>.pcie").
 * Cuttlefish wrote the bridge of QEMU's virt machine; put the device there that the disk with
 * the boot partition hangs under, with the address this machine's device tree has for it.
 */
static size_t board_fix_boot_devices(char *buf, size_t text, size_t len) {
    static const char key[] = "androidboot.boot_devices=";
    const void *fdt = get_fdt();
    void *boot = part_get("boot_a");
    const bool on_ufs = boot && strncmp(part_get_disk(boot), "ufs", 3) == 0;
    char line[64];
    uint64_t addr;

    if (!fdt || fdt_check_header(fdt) ||
        !fdt_node_address(fdt, fdt_node_offset_by_compatible(fdt, -1, on_ufs ?
                          "samsung,exynos-ufs" : "pci-host-ecam-generic"), &addr)) {
        return text;
    }
    const size_t new_len = snprintf(line, sizeof(line), "%s%llx.%s", key,
                                    (unsigned long long)addr, on_ufs ? "ufs" : "pcie");

    for (size_t pos = 0; pos < text;) {
        char *eol = memchr(buf + pos, '\n', text - pos);
        const size_t old_len = eol ? (size_t)(eol - (buf + pos)) : text - pos;

        if (old_len >= sizeof(key) - 1 && memcmp(buf + pos, key, sizeof(key) - 1) == 0) {
            if (text - old_len + new_len >= len) {
                return text;
            }
            memmove(buf + pos + new_len, buf + pos + old_len, text - pos - old_len);
            memcpy(buf + pos, line, new_len);
            return text - old_len + new_len;
        }
        pos += old_len + 1;
    }
    return text;
}

/* The key of a "key=value" or "key:=value" line (spaces around the key allowed). */
static size_t bootconfig_key(const char *line, size_t n, const char **key) {
    size_t a = 0, b;

    while (a < n && line[a] == ' ') {
        a++;
    }
    b = a;
    while (b < n && line[b] != '=' && line[b] != ':' && line[b] != ' ') {
        b++;
    }
    *key = line + a;
    return b - a;
}

/*
 * Cuttlefish writes the values given with --extra_bootconfig_args "key:=value" (replace what
 * Cuttlefish itself sets) as extra lines, in no fixed order. The kernel's bootconfig parser
 * accepts ":=" only after the first definition of the key; one placed before it makes the
 * whole bootconfig invalid ("Value is redefined"), and Android boots without any androidboot
 * value (into recovery). Resolve the replacements here: every key that has a ":=" line keeps
 * only that value, written once as "key=value".
 */
static size_t board_apply_bootconfig_overrides(char *buf, size_t text, size_t len) {
    char *out = malloc(len);
    size_t o = 0;

    if (!out) {
        return text;
    }
    /* first the lines whose key has no replacement */
    for (size_t pos = 0; pos < text;) {
        char *eol = memchr(buf + pos, '\n', text - pos);
        const size_t n = eol ? (size_t)(eol - (buf + pos)) : text - pos;
        const char *key;
        const size_t klen = bootconfig_key(buf + pos, n, &key);
        bool replaced = false;

        for (size_t q = 0; q < text && klen;) {
            char *e2 = memchr(buf + q, '\n', text - q);
            const size_t n2 = e2 ? (size_t)(e2 - (buf + q)) : text - q;
            const char *k2;
            const size_t k2len = bootconfig_key(buf + q, n2, &k2);
            const char *rest = k2 + k2len;

            while (rest < buf + q + n2 && *rest == ' ') {
                rest++;
            }
            if (k2len == klen && memcmp(k2, key, klen) == 0 && rest + 1 < buf + q + n2 &&
                rest[0] == ':' && rest[1] == '=') {
                replaced = true;
                break;
            }
            q += n2 + 1;
        }
        if (!replaced && o + n + 1 < len) {
            memcpy(out + o, buf + pos, n);
            o += n;
            out[o++] = '\n';
        }
        pos += n + 1;
    }
    /* then each replacement as an ordinary definition */
    for (size_t pos = 0; pos < text;) {
        char *eol = memchr(buf + pos, '\n', text - pos);
        const size_t n = eol ? (size_t)(eol - (buf + pos)) : text - pos;
        const char *key;
        const size_t klen = bootconfig_key(buf + pos, n, &key);
        const char *rest = key + klen;

        while (rest < buf + pos + n && *rest == ' ') {
            rest++;
        }
        if (klen && rest + 1 < buf + pos + n && rest[0] == ':' && rest[1] == '=') {
            const char *val = rest + 2;
            const size_t vlen = (size_t)(buf + pos + n - val);

            if (o + klen + 1 + vlen + 1 < len) {
                memcpy(out + o, key, klen);
                o += klen;
                out[o++] = '=';
                memcpy(out + o, val, vlen);
                o += vlen;
                out[o++] = '\n';
                printf("board: bootconfig %.*s replaced by %.*s\n", (int)klen, key, (int)vlen, val);
            }
        }
        pos += n + 1;
    }
    memcpy(buf, out, o);
    free(out);
    return o;
}

/*
 * What the hypervisor offers to Android, set by the bootloader as AVF expects
 * (packages/modules/Virtualization/docs/abl.md); init turns these into ro.boot.hypervisor.*,
 * which the Virtualization service reads before it creates any VM. Entered at EL2, the
 * kernel runs pKVM (the boot image's command line has kvm-arm.mode=protected, see
 * board_extra_cmdline), which runs both protected and ordinary VMs. The version is free-form;
 * AVF recognises pKVM by the prefix "kvm.arm-protected" (libs/hypervisor_props, is_pkvm).
 * Entered at EL1 there is no hypervisor and nothing is added.
 */
static size_t board_add_hypervisor(char *buf, size_t text, size_t len) {
    static const char lines[] =
        "androidboot.hypervisor.version=kvm.arm-protected\n"
        "androidboot.hypervisor.vm.supported=1\n"
        "androidboot.hypervisor.protected_vm.supported=1\n";
    const size_t sep = (text && buf[text - 1] != '\n') ? 1 : 0;

    if (!board_kernel_at_el2()) {
        return text;
    }
    if (text + sep + sizeof(lines) - 1 >= len) {
        printf("board: no room for the hypervisor bootconfig\n");
        return text;
    }
    if (sep) {
        buf[text++] = '\n';
    }
    memcpy(buf + text, lines, sizeof(lines) - 1);
    return text + sizeof(lines) - 1;
}

/*
 * The partition is the bootconfig text followed by padding and an AVB footer in the last
 * 64 bytes ("AVBf", version, then the size of the text as a big-endian 64 bit number).
 */
size_t board_bootconfig(char *buf, size_t len) {
    void *part = part_get("bootconfig");
    size_t text = 0;

    if (!part) {
        return board_add_hypervisor(buf, 0, len);
    }

    const size_t size = part_get_size_in_bytes(part);
    uint8_t *img = malloc(size);
    if (!img || size < 64 || part_read(part, img)) {
        free(img);
        return board_add_hypervisor(buf, 0, len);
    }

    const uint8_t *footer = img + size - 64;
    if (memcmp(footer, "AVBf", 4) == 0) {
        uint64_t original = 0;

        for (int i = 0; i < 8; i++) {
            original = (original << 8) | footer[12 + i];
        }
        text = (original < size) ? original : 0;
    } else {
        text = strnlen((const char *)img, size);
    }

    if (text >= len) {
        printf("board: bootconfig partition text too large (%zu bytes)\n", text);
        text = 0;
    }
    memcpy(buf, img, text);
    free(img);
    text = board_fix_boot_devices(buf, text, len);
    text = board_apply_bootconfig_overrides(buf, text, len);
    return board_add_hypervisor(buf, text, len);
}

/* Value of one "key=value" line of the board's bootconfig. Returns false when it is absent. */
static bool board_bootconfig_value(const char *key, char *value, size_t len) {
    static char text[32768];
    static size_t text_len;
    static bool loaded;
    const size_t key_len = strlen(key);

    if (!loaded) {
        text_len = board_bootconfig(text, sizeof(text) - 1);
        text[text_len] = '\0';
        loaded = true;
    }

    for (const char *line = text; line && *line; line = strchr(line, '\n')) {
        if (*line == '\n') {
            line++;
        }
        if (strncmp(line, key, key_len) == 0 && line[key_len] == '=') {
            const char *v = line + key_len + 1;
            const char *end = strchr(v, '\n');
            const size_t n = MIN(end ? (size_t)(end - v) : strlen(v), len - 1);

            memcpy(value, v, n);
            value[n] = '\0';
            return true;
        }
    }
    return false;
}

void board_serialno(char *buf, size_t len) {
    if (!board_bootconfig_value("androidboot.serialno", buf, len)) {
        strlcpy(buf, "unknown", len);
    }
}

/*
 * Network for fastboot.
 *
 * LK's default is to start DHCP on every interface as soon as its driver registers it. The
 * bootloader has no use for the network on a normal boot, so the interfaces are only noted
 * here and one is configured when fastboot starts.
 *
 * Cuttlefish gives the guest two NICs: "mobile" (MAC 00:1a:11:e0:..) and "ethernet"
 * (00:1a:11:e1:..). The ethernet one is bridged on the host (cvd-ebr, 192.168.98.1/24) and
 * the device's address on it is in the bootconfig (androidboot.auto_eth_guest_addr).
 */
static netif_t *board_netifs[4];
static unsigned int board_netif_count;

void netif_registration_callback(netif_t *n) {
    if (board_netif_count < countof(board_netifs)) {
        board_netifs[board_netif_count++] = n;
    }
}

int board_fastboot_net_up(char *addr, size_t len) {
    netif_t *eth = NULL;
    char text[32];
    ipv4_addr_t ip;

    for (unsigned int i = 0; i < board_netif_count; i++) {
        if (board_netifs[i]->mac_address[3] == 0xe1) {
            eth = board_netifs[i];
        }
    }
    if (!eth && board_netif_count) {
        eth = board_netifs[board_netif_count - 1];
    }
    if (!eth) {
        return ERR_NOT_FOUND;
    }

    if (board_bootconfig_value("androidboot.auto_eth_guest_addr", text, sizeof(text)) &&
        minip_parse_ipaddr_checked(text, strlen(text), &ip) == NO_ERROR) {
        const uint8_t *b = (const uint8_t *)&ip;

        netif_set_ipv4_addr(eth, ip, 24);
        minip_set_gateway(IPV4(b[0], b[1], b[2], 1));
        minip_set_configured();
    } else {
        /* no address from the board: ask the host's DHCP server */
        minip_start_dhcp(eth);
        if (minip_wait_for_configured(10000) != NO_ERROR) {
            return ERR_TIMED_OUT;
        }
        ip = eth->ipv4_addr;
    }

    const uint8_t *b = (const uint8_t *)&ip;
    snprintf(addr, len, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return 0;
}

static void pci_stop_dma(pci_location_t loc, void *cookie) {
    uint16_t command;

    /* Clearing bus mastering makes QEMU's virtio-pci devices stop their queues. */
    if (pci_read_config_half(loc, PCI_CONFIG_COMMAND, &command) == NO_ERROR) {
        pci_write_config_half(loc, PCI_CONFIG_COMMAND, command & ~PCI_COMMAND_BUS_MASTER_EN);
    }
}

/* Trusty fast calls (trusty/kernel/lib/sm/include/lib/sm/smcall.h): entity 60, 32-bit */
#define SMC_FC_GET_VERSION_STR  0xbc00000aU     /* x1 = index, -1 asks for the length */

/* the SMC instruction as PSCI uses it; any SMCCC call goes the same way */
int psci_call(ulong arg0, ulong arg1, ulong arg2, ulong arg3);
extern uint32_t psci_force_smc;     /* set when the device tree names SMC as the conduit */

void board_secure_os_probe(void) {
    char version[128];
    int len;

    if (!psci_force_smc && arm64_get_boot_el() != 2) {
        printf("secure OS: no EL3 monitor to ask\n");
        return;
    }
    /*
     * Only Trusty's own SMC interface is asked. With a partition manager in the secure world
     * (SPMD + Hafnium) the answer is "unknown call": a secure OS is then a partition reached
     * through FF-A, and FF-A is not probed here on purpose. FFA_VERSION fixes the version for
     * the whole normal world; a different request later is refused, and pKVM, which sits
     * between the kernel and the SPMC, then fails to initialise.
     */
    len = psci_call(SMC_FC_GET_VERSION_STR, (ulong)-1, 0, 0);
    if (len <= 0) {
        printf("secure OS: no Trusty dispatcher (monitor answered %d)\n", len);
        return;
    }
    if (len > (int)sizeof(version) - 1) {
        len = sizeof(version) - 1;
    }
    for (int i = 0; i < len; i++) {
        version[i] = (char)psci_call(SMC_FC_GET_VERSION_STR, i, 0, 0);
    }
    version[len] = '\0';
    while (len > 0 && (version[len - 1] == '\n' || version[len - 1] == '\0')) {
        version[--len] = '\0';
    }
    /*
     * Only the version string: negotiating the API version (SMC_FC_API_VERSION) is left to
     * the kernel's Trusty driver.
     */
    printf("secure OS: Trusty (%s)\n", version);
}

void board_quiesce(void) {
    pci_bus_mgr_visit_devices(pci_stop_dma, NULL);
#if WITH_DEV_UFS
    ufs_stop();
#endif

    /* LK's tick is the virtual timer. */
    ARM64_WRITE_SYSREG(cntv_ctl_el0, 0UL);
}

void board_reset(void) {
    psci_system_reset();
    for (;;) {
    }
}
