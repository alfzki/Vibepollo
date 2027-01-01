# SELinux validation on Fedora Workstation

Keep SELinux in Enforcing mode. Vibepollo does not ship or install a custom
SELinux policy module at present. The former experimental module granted
permissions to the shared system domain `init_t` and generic device/runtime
types; it must not be used as a workaround for GNOME integration.

If you previously installed that experimental module manually, verify its
identity with `sudo semodule -l` and remove it with
`sudo semodule -r vibepollo` only if it is the obsolete module you installed.
Package installation does not change administrator-managed SELinux policy.

For development, reproduce the affected operation on an Enforcing Fedora
test system and inspect the actual denials:

```bash
getenforce
sudo ausearch -m avc,user_avc -ts recent -i
```

A custom policy, if necessary, must use dedicated Vibepollo process domains
and file types, explicit transitions for the machine host and broker, and
minimal permissions for the bound session sockets and specific devices.
Preserve the existing UID, capability, and session-generation boundaries.
Do not turn raw audit logs into policy automatically or grant additional
permissions to `init_t`, generic runtime files, or generic character devices.

Validate desktop and greeter binding, display restoration, capture, input,
audio, login/logout and package lifecycle on a real Enforcing installation
before publishing any replacement policy. Until that validation is complete,
SELinux compatibility is conditional on the installed distribution policy.
