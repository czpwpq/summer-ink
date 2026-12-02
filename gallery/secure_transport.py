"""SIE1 device transport. Provision tokens over trusted LAN or origin TLS only.

Token digests are secret PSKs here, not safe-to-publish password verifiers.
Each random request nonce derives a separate response key. Bind the raw request
target, device identity, nonce and envelope header to authenticated encryption.
"""
import hashlib
import hmac
import re
import secrets
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

AUTH_LABEL = b'SummerInk/auth/v1'
RESPONSE_LABEL = b'SummerInk/response/v1\n'

def canonical(target, hardware, nonce):
    if not re.fullmatch(r'[0-9a-f]{32}', nonce):
        raise ValueError('Invalid nonce')
    return ('GET\n' + target + '\n' + hardware + '\n' + nonce).encode('ascii')

def proof(psk, message):
    key = hmac.digest(psk, AUTH_LABEL, 'sha256')
    return hmac.digest(key, message, 'sha256').hex()

def response_key(psk, message):
    return hmac.digest(psk, RESPONSE_LABEL + message, 'sha256')

def seal(key, message, body):
    iv = secrets.token_bytes(12)
    header = b'SIE1' + iv + len(body).to_bytes(4, 'big')
    return header + AESGCM(key).encrypt(iv, bytes(body), message + header)
