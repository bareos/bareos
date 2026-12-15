# OS lifecycle check for `.matrix.yml`

Checked 2026-12-15. This records vendor lifecycle status for the operating
systems listed in `.matrix.yml`; it does not change or prescribe CI
configuration.

## Build targets

| Matrix target | Vendor lifecycle status as of check date |
|---|---|
| Ubuntu 22.04 | Standard security maintenance through May 2027. |
| Ubuntu 24.04 | Standard security maintenance through May 2029. |
| Ubuntu 26.04 | Standard security maintenance through May 2031. |
| SUSE Linux Enterprise 15 SP7 (`sle157`) | General support through 2031-07-31; LTSS through 2034-07-31. LTSS Core may extend support through December 2037. |
| SUSE Linux Enterprise 16.0 (`sle160`) | General support through 2027-11-30; the SUSE lifecycle table lists LTS through 2030-11-30. |
| Fedora 43 | **EOL since 2026-12-02.** Removed from the matrix by this change. |
| Fedora 44 and 45 | Fedora documents approximately 13 months of support and EOL four weeks after N+2 ships. Exact EOL dates are not listed yet. |
| Debian 12 | Full Debian support ended 2026-07-11; LTS continues through 2028-06-30 for supported architectures. |
| Debian 13 | Full Debian support through 2028-08-09; LTS through 2030-06-30. |
| RHEL 8, 9, and 10 | Red Hat states a ten-year lifecycle for each. Approximate ten-year endpoints are May 2029, May 2032, and May 2035 respectively; Red Hat says future lifecycle dates are approximate and subject to change. |
| FreeBSD 14 and 15 | The stable branches have expected EOL dates of 2028-11-30 and 2029-12-31. These are major-branch dates, not a guarantee for every minor release; `.matrix.yml` does not pin a minor release. |
| macOS 26 | Apple does not publish a fixed macOS EOL date on its security-releases page. `.matrix.yml` identifies major version 26, not a specific point release. |
| Windows 11 | `.matrix.yml` specifies `windows-11-64`, not a Windows feature release. Support is release- and edition-specific: for Home/Pro, 24H2 ended 2026-10-14, 25H2 ends 2027-10-13, and 26H1 ends 2028-03-15. The matrix does not say which applies. |

## Additional test images

These are listed as `CUSTOM_TEST_IMAGES`, not separate primary OS build
targets:

| Image(s) | Lifecycle status |
|---|---|
| SLE 15 SP6 | General support ended 2025-12-31; LTSS, if subscribed, extends through 2028-12-31. |
| SLE 15 SP7, SLE 16.0 | See the corresponding SLES build-target rows above. |
| openSUSE Leap 15.6 | **EOL since 2026-04-30**; it no longer receives maintenance or security updates. |
| openSUSE Leap 16.0 | Each Leap 16 release receives 24 months of community support; the exact end date for 16.0 is not stated in the release notes. |
| Mageia 9 | Mageia says releases receive at least 18 months' support, or at least three months after the next release, whichever is longer; no fixed Mageia 9 end date is listed. |
| Ubuntu 24.04, Debian 12 | See the corresponding build-target rows above. |
| RHEL, Stream | The matrix does not pin these custom image tags to a major release, so their lifecycle cannot be matched to a specific vendor release from `.matrix.yml` alone. |

## Findings

- Fedora 43 reached EOL thirteen days before this check and is removed from
  the build matrix; Fedora 44 and 45 remain.
- Debian 12 is beyond full Debian support but remains within LTS; this
  distinction matters when interpreting "EOL".
- Windows 11, macOS 26, FreeBSD 14/15, and custom `RHEL`/`Stream` tags do not
  fully specify a vendor-supported release level. Pinning the feature/minor
  release would make lifecycle checks reproducible.
- SLE 15 SP6 and openSUSE Leap 15.6 are EOL test images and have been removed
  from the build matrix. SLE 15 SP7 and SLE 16.0 remain within general
  support; Leap 16.0 is within its stated 24-month community-support window.

## Official sources

All sources below were checked on 2026-12-15.

- Canonical, Ubuntu release cycle: <https://ubuntu.com/about/release-cycle>
- SUSE, product lifecycle policy: <https://www.suse.com/support/policy-products/>
- SUSE, lifecycle table:
  <https://www.suse.com/lifecycle/?_product=SUSE%20Linux%20Enterprise%20Server>
- Fedora, supported releases and lifecycle: <https://docs.fedoraproject.org/en-US/releases/>
- Fedora, EOL releases: <https://docs.fedoraproject.org/en-US/releases/eol/>
- Debian, release lifecycle table: <https://www.debian.org/releases/>
- Debian 12 Bookworm, LTS details: <https://www.debian.org/releases/bookworm/>
- Red Hat, RHEL lifecycle policy: <https://access.redhat.com/support/policy/updates/errata>
- FreeBSD, supported release branches: <https://www.freebsd.org/security/>
- Apple, security releases: <https://support.apple.com/en-us/100100>
- Microsoft, Windows 11 Home and Pro lifecycle: <https://learn.microsoft.com/en-us/lifecycle/products/windows-11-home-and-pro>
- openSUSE Leap 16.0 release notes: <https://doc.opensuse.org/release-notes/x86_64/openSUSE/Leap/16.0/release-notes-leap-160.txt>
- openSUSE Leap 15 EOL announcement:
  <https://news.opensuse.org/2026/04/01/leap-15-eol/>
- openSUSE Leap 16 support announcement:
  <https://news.opensuse.org/2025/09/03/leap-16-doubles-support/>
- Mageia support and lifecycle: <https://www.mageia.org/en/support/>
