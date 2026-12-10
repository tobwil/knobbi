"""TLS for knobd's own HTTPS requests (ntfy, cover lookup).

Python from python.org ships without CA certificates until "Install Certificates.command" runs,
and then every HTTPS request fails. Fall back to the CA bundle macOS keeps in /etc/ssl/cert.pem.
"""

from __future__ import annotations

import functools
import os
import ssl

SYSTEM_BUNDLE = "/etc/ssl/cert.pem"


@functools.cache
def context() -> ssl.SSLContext:
    ctx = ssl.create_default_context()
    if not ctx.get_ca_certs() and not ssl.get_default_verify_paths().cafile and os.path.exists(SYSTEM_BUNDLE):
        ctx.load_verify_locations(SYSTEM_BUNDLE)
    return ctx
