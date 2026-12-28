# Security

## Policy

Report suspected vulnerabilities privately through
[GitHub Security Advisories](https://github.com/timlaing/dovecot-jmap-plugin/security/advisories/new).
See [SECURITY.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/SECURITY.md)
for the full policy.

## Scaffold posture

- The plugin registers no endpoints or hooks and cannot expose mail data.
- CI runs secret scanning (`gitleaks`) and dependency review on pull requests.
- GitHub secret scanning with push protection is enabled on the repository.

## Target security model

- Authentication derived from Dovecot's validated user context, never from
  client-supplied identity fields.
- Explicit capability and scope checks at the HTTP boundary.
- Strict request size, batch size and concurrency bounds.
- No active HTML rendering, no external fetching, no instruction-following
  from message content.
- Synthetic fixtures only: never develop with real mail or credentials.
