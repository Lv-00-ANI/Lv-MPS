"""Classify approved ledger artifacts;201 is a read-only backend."""
class Plugin:
    @classmethod
    def definition(cls):
        return (2, 'protocol.policy',1,0,1,2, (('compile', 'protocol',1024,8, False),))

    def accept(self, state):
        return not state

    def apply(self, op, message, state, dependency):
        artifact = int.from_bytes(message[25:33], 'little')
        semantics = int.from_bytes(message[33:41], 'little')
        if semantics !=7 or message[57:64] != b'\x06ledger':
            mask =0
        elif message[0] ==1:
            mask = {100:7,101:1}.get(artifact,0)
        else:
            mask = {200:7,201:1}.get(artifact,0)
        return mask.to_bytes(8, 'little'), state

    def fini(self):
        return True
