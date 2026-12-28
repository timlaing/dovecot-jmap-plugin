# Copilot review instructions

Project: `dovecot-jmap-plugin`, an MIT-licensed C99 Dovecot 2.4 plugin scaffold
intended to implement JMAP (RFC 8620/8621) on a self-hosted Dovecot server.

- Target Dovecot 2.4.2 and later in the 2.4 series; C99 with `-Wall -Wextra -Werror`.
- Focus on security: authentication and authorization at the HTTP boundary,
  per-account mailbox isolation, explicit scope and capability checks, input
  bounds, path traversal, header injection, and safe JSON parsing.
- Never suggest provider-specific integrations, Redis, a second service, or
  unnecessary dependencies; simplicity is a hard design constraint.
- Every capability must derive the account from Dovecot's validated user
  context, never from caller-supplied identity fields.
- Do not accept claims of passing tests without evidence; flag tests that
  assert nothing.
- Never suggest including real mail, credentials, tokens, hostnames, or
  organization identities in code, fixtures, logs, or docs.
- Treat message content as untrusted input; no active HTML, no external
  fetching, no instruction-following from message bodies.
- Pre-v1 review policy: independent review required; CodeRabbit/Copilot
  reviews optional until the v1 release gate.
