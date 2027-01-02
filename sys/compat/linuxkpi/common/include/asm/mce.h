/* Public domain. */

#ifndef _LINUXKPI_ASM_MCE_H_
#define _LINUXKPI_ASM_MCE_H_

enum mce_notifier_prios {
    MCE_PRIO_UC = 0x05,
};

struct mce {
    uint64_t status;
    uint64_t misc;
    uint64_t addr;
    uint64_t synd;
    uint64_t ipid;
    uint64_t time;
    uint8_t bank;
};

struct notifier_block;
static inline void
mce_register_decode_chain(struct notifier_block *nb __unused)
{

}

static inline void
mce_unregister_decode_chain(struct notifier_block *nb __unused)
{

}

#endif /* _LINUXKPI_ASM_MCE_H_ */
