# QTEE (qcomtee) patches for Linux 7.3-rc2

- `0001-tee-qcomtee-large-memory-objects-from-CMA.patch`: the qcomtee shared
  memory pool hands QTEE physically contiguous buffers (the SHM bridge
  needs that) from the page allocator, which stops at `MAX_PAGE_ORDER`
  (4 MiB). A legacy QSEECom trusted app is loaded from one memory object
  holding its whole ELF (`uff_gx`, the fingerprint app, is 15 MiB), so
  buffers above that limit now come from CMA through `dma_alloc_pages()` on
  the qcomtee platform device (no IOMMU, 32-bit mask; the 128 MiB CMA area
  sits below 4 GiB). Smaller buffers keep the old path.

Built as a module (`CONFIG_QCOMTEE=m`) and installed in the phone's private
module tree with `scripts/install-phone-modules.sh`; load it with
`modprobe -d /opt/oneplus13-audio/root qcomtee`.
