# SELinux Policy for Vibepollo on Fedora Workstation

Fedora runs SELinux in `Enforcing` mode by default. Rather than disabling
SELinux, build and install the minimal `vibepollo` policy module:

```bash
checkmodule -M -m -o vibepollo.mod packaging/linux/selinux/vibepollo.te
semodule_package -o vibepollo.pp -m vibepollo.mod
sudo semodule -i vibepollo.pp
```

If live testing reports any remaining AVC denials on a specific Fedora release
or GPU driver, inspect them directly:

```bash
sudo ausearch -m avc -ts recent | audit2allow
```

To remove the module later:

```bash
sudo semodule -r vibepollo
```
