# Versioning

1. Bump `version` in root `VERSION` when publishing a release.
2. Tag git `vX.Y.Z` matching `VERSION.version`.
3. Optionally fill `firmware_url` / `filesystem_url` with release asset links.
4. Devices poll `VERSION` over HTTPS; no auth required for public metadata.
