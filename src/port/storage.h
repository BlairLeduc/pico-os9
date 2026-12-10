/* storage.h — FatFs volume mount on SD card (Core 1 only). */
#ifndef PICO_OS9_STORAGE_H
#define PICO_OS9_STORAGE_H

int  storage_mount(void);
void storage_unmount(void);

#endif /* PICO_OS9_STORAGE_H */
