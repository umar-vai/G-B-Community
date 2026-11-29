import { memo } from '../../lib/teact/teact';

import { GB_SOURCE_URL } from '../../config';

// GB: says what this app is on the first screens. Plain English on purpose
const GbNotice = () => (
  <p className="gb-notice">
    An unofficial app that uses the Telegram API. It is not made by Telegram.
    <br />
    <a href={GB_SOURCE_URL} target="_blank" rel="noopener noreferrer">Source code</a>
    {' · '}
    <a href="/download">Windows app</a>
  </p>
);

export default memo(GbNotice);
