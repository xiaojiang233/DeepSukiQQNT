# Capability and verification status

The runtime implements a session client, a OneBot 11 adapter, a Milky adapter,
and a C ABI. Automated coverage uses synthetic input and loopback services.
One account has been used for login, contact synchronization, and message
delivery; this does not establish complete coverage or long-term stability.

| Area | Status | Limits |
| --- | --- | --- |
| Session and transport | Login, credential restore, registration, heartbeat, reconnect, and signing-provider integration. | Long-running stability and account-specific behavior need further testing. |
| Messaging | Text, mentions, replies, selected media, and incoming events. | Some message types and media flows require additional live validation. |
| Contacts and moderation | Friend and group lists, member lookup, and selected group operations. | Feature availability and response schemas vary. |
| Forwarded messages | Upload, retrieval, and card construction. | Real-client rendering and nested media remain incompletely verified. |
| OneBot 11 and Milky | HTTP and WebSocket adapters with authentication support. OneBot can configure multiple forward and reverse endpoints and provides a private input-status action. Each OneBot endpoint and the Milky adapter has its own `report_self_message` switch, off by default. The runtime answers `#suki` with the version and online duration before either adapter sees that message. | Not every action or edge case is implemented; input-status rendering requires live verification. |
| Native C ABI | Session creation, event handling, sending, and adapter lifecycle. | The caller must manage handles and callbacks as documented in the header. |

Unsupported operations return an explicit error rather than a simulated result.
