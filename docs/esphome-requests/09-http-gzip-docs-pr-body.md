## Description

Adds a "Compressed Firmware" section to the HTTP request OTA page: a gzip file is detected by itself, how to make one the ESP32 can inflate (a 4 KB window), that the MD5 is the compressed file's, what it needs in memory, and that a device must already run the release with this change.

**Related issue (if applicable):** n/a

**Pull request in [esphome](https://github.com/esphome/esphome) with YAML changes (if applicable):**

- esphome/esphome#<esphome PR number>

## Checklist

- [x] I am merging into `next` because this is new documentation that has a matching pull-request in [esphome](https://github.com/esphome/esphome) as linked above.

or

- [ ] I am merging into `current` because this is a fix, change and/or adjustment in the current documentation and is not for a new component or feature.

- [ ] Link added in `/src/content/docs/components/index.mdx` when creating new documents for new components or cookbook.
