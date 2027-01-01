#ifndef __wasilibc_linux_magic_h
#define __wasilibc_linux_magic_h

// Linux's filesystem magic numbers, as statfs and fstatfs report them in
// f_type. Waffle's own filesystems report the first group, and a host
// directory mount reports the host filesystem's own number. The spellings
// match Linux's <linux/magic.h>, so a program that defines one itself
// repeats the same definition.

#define TMPFS_MAGIC 0x01021994
#define PROC_SUPER_MAGIC 0x9fa0
#define DEVPTS_SUPER_MAGIC 0x1cd1
#define PIPEFS_MAGIC 0x50495045
#define SOCKFS_MAGIC 0x534F434B
#define ANON_INODE_FS_MAGIC 0x09041934

#define EXT2_SUPER_MAGIC 0xEF53
#define EXT3_SUPER_MAGIC 0xEF53
#define EXT4_SUPER_MAGIC 0xEF53
#define XFS_SUPER_MAGIC 0x58465342
#define BTRFS_SUPER_MAGIC 0x9123683E

// Linux's network filesystems and its USB devices, which a program asks for
// to tell a remote or synthetic mount from a local one.
#define AFS_SUPER_MAGIC 0x5346414F
#define CODA_SUPER_MAGIC 0x73757245
#define NCP_SUPER_MAGIC 0x564c
#define NFS_SUPER_MAGIC 0x6969
#define SMB_SUPER_MAGIC 0x517B
#define USBDEVICE_SUPER_MAGIC 0x9fa2

#endif
