# Privacy

This project does not collect telemetry, send mail content to third parties, or
require external services.

Development and CI use synthetic fixtures. Never commit or transmit real mail
content, credentials, tokens, hostnames, or organization identities.

When JMAP endpoints are implemented, message data must be read only from the
local Dovecot storage under the authenticated account and never cached beyond
the lifetime of a request.
