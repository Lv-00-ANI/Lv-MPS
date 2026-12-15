"""Trusted project manager. Only manager artifact12 may succeed us."""
class Plugin:
    @classmethod
    def definition(cls):
        return (2, 'meta.policy',1,0,1,1, (('authorize', 'protocol',1024,1, False),))

    def accept(self, state):
        return not state

    def apply(self, op, message, state, dependency):
        action = message[0]
        artifact = int.from_bytes(message[25:33], 'little')
        if action ==4:
            accepted = artifact ==12
        else:
            accepted = action in (1,2) and artifact in (100,101)
        return bytes([accepted]), state

    def fini(self):
        return True
