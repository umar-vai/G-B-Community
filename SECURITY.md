# Security policy

G&B Community is independently maintained and includes a Windows desktop client, browser/web code, a local transfer engine and online services. No independent security certification or guaranteed support window is claimed.

## Reporting

Use [Report a vulnerability](https://github.com/umar-vai/G-B-Community/security/advisories/new) to send a report privately. If you cannot access that form, contact [@umar-vai](https://github.com/umar-vai) through an available private contact method on the profile and request a secure reporting channel. Do not put exploitable details, cookies, tokens, private messages, account IDs or personal data in public issues.

Include the affected version/commit, operating system, minimal synthetic reproduction and impact. Test only authorized systems and data. For upstream-only Telegram Desktop or Web A vulnerabilities, follow the respective upstream security reporting policy.

## Review priorities

- Authenticated local transfer interfaces, consent, token expiry and path handling.
- Feed authorization, account isolation, sensitive session storage, access control and data retention.
- Browser extension host/cookie permissions and user consent.
- Signed updater integrity, source provenance, downgrade/rollback and clean installs.
- Telegram API terms, original copyright, third-party dependency licensing and security fixes.

No production changes are authorized by a security report. Coordinate remediation with the maintainer, validate on isolated environments, and disclose responsibly. See [release safety](docs/release-safety.md).
