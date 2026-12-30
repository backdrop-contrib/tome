<?php
/**
 * @file
 * Asset discovery functions for Tome.
 */

/**
 * Discovers asset references in an HTML page.
 *
 * This collector identifies resources referenced by HTML elements and inline
 * styles. CSS dependencies are expanded in a separate pass.
 *
 * @param string $html
 *   The rendered HTML response.
 * @param string $page_url
 *   The absolute URL of the page containing the references.
 *
 * @return array
 *   An array containing an assets list and an optional error message. Each
 *   asset includes its absolute URL, type, and whether it belongs to the
 *   source site's origin.
 */
function tome_discover_html_assets($html, $page_url) {
  $result = array(
    'assets' => array(),
    'error' => '',
  );

  if (!class_exists('DOMDocument')) {
    $result['error'] = t('PHP DOM support is unavailable; ' .
      'HTML assets could not be discovered.');
    return $result;
  }

  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML(
    '<?xml encoding="UTF-8">' . $html,
    LIBXML_NONET
  );
  libxml_clear_errors();
  libxml_use_internal_errors($previous);

  if (!$loaded) {
    $result['error'] = t('The HTML response could not be parsed for assets.');
    return $result;
  }

  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url(
      $base_nodes->item(0)->getAttribute('href'),
      $page_url
    );
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }
  $nodes = $xpath->query('//*[@src or @href or @srcset or @poster or @data or @style]');
  $assets = array();

  // Backdrop may emit stylesheets as @import rules in inline style elements.
  $style_nodes = $xpath->query('//style');
  foreach ($style_nodes as $style_node) {
    foreach (tome_parse_css_references($style_node->textContent, 'stylesheet') as $reference) {
      $asset_url = tome_resolve_asset_url($reference, $resolution_url);
      if ($asset_url !== FALSE) {
        $assets[$asset_url] = array(
          'url' => $asset_url,
          'type' => 'stylesheet',
          'local' => tome_asset_is_local($asset_url, $page_url),
        );
      }
    }
    foreach (tome_parse_css_references(
      $style_node->textContent,
      'url'
    ) as $reference) {
      $asset_url = tome_resolve_asset_url($reference, $resolution_url);
      if ($asset_url !== FALSE && !isset($assets[$asset_url])) {
        $assets[$asset_url] = array(
          'url' => $asset_url,
          'type' => tome_css_asset_type($asset_url),
          'local' => tome_asset_is_local($asset_url, $page_url),
        );
      }
    }
  }

  foreach ($nodes as $node) {
    // Inline style attributes can contain resources, such as the background
    // image configured on a Layout hero block.
    if ($node->hasAttribute('style')) {
      foreach (tome_parse_css_references(
        $node->getAttribute('style'),
        'url'
      ) as $reference) {
        $asset_url = tome_resolve_asset_url($reference, $resolution_url);
        if ($asset_url !== FALSE && !isset($assets[$asset_url])) {
          $assets[$asset_url] = array(
            'url' => $asset_url,
            'type' => tome_css_asset_type($asset_url),
            'local' => tome_asset_is_local($asset_url, $page_url),
          );
        }
      }
    }

    $tag = strtolower($node->nodeName);
    $attributes = array();

    if ($tag === 'link' && $node->hasAttribute('href')) {
      $rel = preg_split('/\s+/', strtolower(trim($node->getAttribute('rel'))));
      $as = strtolower($node->getAttribute('as'));
      $type = tome_link_asset_type($rel, $as);
      if ($type !== FALSE) {
        $attributes[] = array('href', $type);
      }
    }
    elseif ($tag === 'script' && $node->hasAttribute('src')) {
      $attributes[] = array('src', 'script');
    }
    elseif ($tag === 'img') {
      if ($node->hasAttribute('src')) {
        $attributes[] = array('src', 'image');
      }
      if ($node->hasAttribute('srcset')) {
        $attributes[] = array('srcset', 'image');
      }
    }
    elseif ($tag === 'source') {
      $parent = $node->parentNode;
      $parent_tag = $parent instanceof DOMElement ?
        strtolower($parent->nodeName) : '';
      $type = $parent_tag === 'picture' ? 'image' : 'media';
      if ($node->hasAttribute('src')) {
        $attributes[] = array('src', $type);
      }
      if ($node->hasAttribute('srcset')) {
        $attributes[] = array('srcset', 'image');
      }
    }
    elseif (($tag === 'video' || $tag === 'audio') &&
        $node->hasAttribute('src')) {
      $attributes[] = array('src', 'media');
    }
    elseif ($tag === 'video' && $node->hasAttribute('poster')) {
      $attributes[] = array('poster', 'image');
    }
    elseif ($tag === 'track' && $node->hasAttribute('src')) {
      $attributes[] = array('src', 'media');
    }
    elseif ($tag === 'object' && $node->hasAttribute('data')) {
      $attributes[] = array('data', 'media');
    }
    elseif ($tag === 'embed' && $node->hasAttribute('src')) {
      $attributes[] = array('src', 'media');
    }
    elseif ($tag === 'input' && $node->hasAttribute('src')) {
      if (strtolower($node->getAttribute('type')) === 'image') {
        $attributes[] = array('src', 'image');
      }
    }

    foreach ($attributes as $attribute) {
      list($attribute_name, $type) = $attribute;
      $value = $node->getAttribute($attribute_name);
      $references = $attribute_name === 'srcset' ?
        tome_parse_srcset($value) : array($value);

      foreach ($references as $reference) {
        $url = tome_resolve_asset_url($reference, $resolution_url);
        if ($url === FALSE) {
          continue;
        }

        $assets[$url] = array(
          'url' => $url,
          'type' => $type,
          'local' => tome_asset_is_local($url, $page_url),
        );
      }
    }
  }

  // Backdrop's Icon API exposes icon paths through Backdrop.settings.icons.
  foreach (tome_backdrop_icon_urls($html) as $reference) {
    $asset_url = tome_resolve_asset_url($reference, $resolution_url);
    if ($asset_url !== FALSE) {
      $assets[$asset_url] = array(
        'url' => $asset_url,
        'type' => 'image',
        'local' => tome_asset_is_local($asset_url, $page_url),
      );
    }
  }

  $result['assets'] = array_values($assets);
  return $result;
}

/**
 * Extracts icon URLs from Backdrop.settings.icons in rendered HTML.
 *
 * @param string $html
 *   The rendered HTML response.
 *
 * @return array
 *   Icon URL references.
 */
function tome_backdrop_icon_urls($html) {
  $references = array();
  if (preg_match_all('/"icons"\s*:\s*(\{[^}]*\})/s', $html, $matches)) {
    foreach ($matches[1] as $icons_json) {
      $icons = json_decode($icons_json, TRUE);
      if (is_array($icons)) {
        foreach ($icons as $reference) {
          if (is_string($reference) && $reference !== '') {
            $references[] = $reference;
          }
        }
      }
    }
  }
  return array_values(array_unique($references));
}

/**
 * Discovers dependencies referenced by CSS stylesheets.
 *
 * Local stylesheets are retrieved and inspected recursively. External
 * stylesheets are recorded but not fetched, avoiding requests to arbitrary
 * third-party hosts during generation.
 *
 * @param array $assets
 *   Assets discovered in HTML, keyed by absolute URL.
 * @param string $page_url
 *   The absolute URL of the page being generated.
 *
 * @return array
 *   An array containing the expanded assets and any discovery errors.
 */
function tome_discover_css_assets($assets, $page_url) {
  $queue = array();
  $processed = array();
  $errors = array();

  foreach ($assets as $asset) {
    if ($asset['type'] === 'stylesheet') {
      $queue[] = $asset['url'];
    }
  }

  // Keep a hard limit in case a site has an unusually large CSS dependency
  // graph. The URL-keyed asset collection also prevents circular imports.
  $request_limit = 500;
  while (!empty($queue) && count($processed) < $request_limit) {
    $stylesheet_url = array_shift($queue);
    if (isset($processed[$stylesheet_url])) {
      continue;
    }
    $processed[$stylesheet_url] = TRUE;

    if (!tome_asset_is_local($stylesheet_url, $page_url)) {
      continue;
    }

    $response = backdrop_http_request($stylesheet_url, array(
      'timeout' => 20,
      'max_redirects' => 3,
    ));
    if (empty($response->code) || $response->code != 200 || !isset($response->data)) {
      $reason = !empty($response->error) ? $response->error :
        (!empty($response->status_message) ? $response->status_message : 'CSS request failed');
      $errors[] = array('url' => $stylesheet_url, 'reason' => $reason);
      continue;
    }

    foreach (tome_parse_css_references($response->data, 'stylesheet') as $reference) {
      $asset_url = tome_resolve_asset_url($reference, $stylesheet_url);
      if ($asset_url === FALSE) {
        continue;
      }
      if (!isset($assets[$asset_url])) {
        $assets[$asset_url] = array(
          'url' => $asset_url,
          'type' => 'stylesheet',
          'local' => tome_asset_is_local($asset_url, $page_url),
        );
      }
      if (!isset($processed[$asset_url])) {
        $queue[] = $asset_url;
      }
    }

    foreach (tome_parse_css_references($response->data, 'url') as $reference) {
      $asset_url = tome_resolve_asset_url($reference, $stylesheet_url);
      if ($asset_url === FALSE || isset($assets[$asset_url])) {
        continue;
      }
      $assets[$asset_url] = array(
        'url' => $asset_url,
        'type' => tome_css_asset_type($asset_url),
        'local' => tome_asset_is_local($asset_url, $page_url),
      );
    }
  }

  if (!empty($queue)) {
    $errors[] = array(
      'url' => '',
      'reason' => t('CSS discovery stopped after the limit of @limit stylesheets.', array('@limit' => $request_limit)),
    );
  }

  return array('assets' => $assets, 'errors' => $errors);
}

/**
 * Extracts URL references from CSS.
 *
 * @param string $css
 *   CSS source text.
 * @param string $kind
 *   Either 'stylesheet' for @import references or 'url' for url() references.
 *
 * @return array
 *   URL references, excluding data URLs and fragment-only references.
 */
function tome_parse_css_references($css, $kind) {
  $references = array();
  // Ignore references inside comments.
  $css = preg_replace('!/\*.*?\*/!s', '', $css);

  if ($kind === 'stylesheet') {
    $pattern = '/@import\s+(?:url\(\s*(?:"([^"]*)"|\'([^\']*)\'|([^)]*?))\s*\)|"([^"]*)"|\'([^\']*)\')/i';
    if (preg_match_all($pattern, $css, $matches, PREG_SET_ORDER)) {
      foreach ($matches as $match) {
        for ($i = 1; $i <= 5; $i++) {
          if (isset($match[$i]) && $match[$i] !== '') {
            $reference = trim($match[$i], " \t\n\r\0\x0B\"'");
            if ($reference !== '' && stripos($reference, 'data:') !== 0 && $reference[0] !== '#') {
              $references[] = $reference;
            }
            break;
          }
        }
      }
    }
  }
  else {
    if (preg_match_all('/url\(\s*(?:"([^"]*)"|\'([^\']*)\'|([^)]*?))\s*\)/i', $css, $matches, PREG_SET_ORDER)) {
      foreach ($matches as $match) {
        for ($i = 1; $i <= 3; $i++) {
          if (isset($match[$i]) && $match[$i] !== '') {
            $reference = trim($match[$i], " \t\n\r\0\x0B\"'");
            if ($reference !== '' && stripos($reference, 'data:') !== 0 && $reference[0] !== '#') {
              $references[] = $reference;
            }
            break;
          }
        }
      }
    }
  }

  return array_values(array_unique($references));
}

/**
 * Determines the likely asset type of a CSS url() reference.
 *
 * @param string $url
 *   An absolute asset URL.
 *
 * @return string
 *   The asset type for the generation report.
 */
function tome_css_asset_type($url) {
  $path = parse_url($url, PHP_URL_PATH);
  $extension = strtolower(pathinfo($path, PATHINFO_EXTENSION));
  if (in_array($extension, array('woff', 'woff2', 'ttf', 'otf', 'eot'))) {
    return 'font';
  }
  if (in_array($extension, array('png', 'jpg', 'jpeg', 'gif', 'svg', 'webp', 'avif', 'ico'))) {
    return 'image';
  }
  return 'resource';
}

/**
 * Determines whether a link element references a downloadable asset.
 *
 * @param array $rel
 *   The tokens from the link element's rel attribute.
 * @param string $as
 *   The link element's as attribute, if present.
 *
 * @return string|false
 *   The asset type, or FALSE if the link is not an asset reference.
 */
function tome_link_asset_type($rel, $as) {
  if (in_array('stylesheet', $rel) || $as === 'style') {
    return 'stylesheet';
  }
  if (in_array('modulepreload', $rel)) {
    return 'script';
  }
  if (in_array('manifest', $rel)) {
    return 'manifest';
  }
  if (in_array('preload', $rel) &&
      in_array($as, array('script', 'image', 'font'))) {
    return $as;
  }
  if (in_array('icon', $rel) || in_array('apple-touch-icon', $rel) ||
      in_array('mask-icon', $rel) || in_array('shortcut', $rel)) {
    return 'image';
  }

  return FALSE;
}

/**
 * Splits a srcset attribute into its candidate URLs.
 *
 * @param string $srcset
 *   The srcset attribute value.
 *
 * @return array
 *   Candidate URL strings.
 */
function tome_parse_srcset($srcset) {
  $references = array();
  if (preg_match_all('/(?:^|,)\s*(data:\S+|[^\s,]+)(?:\s+[^,]+)?/i',
      $srcset, $matches)) {
    foreach ($matches[1] as $reference) {
      if (stripos($reference, 'data:') !== 0) {
        $references[] = $reference;
      }
    }
  }
  return $references;
}

/**
 * Resolves an asset reference against the page URL.
 *
 * @param string $reference
 *   The URL reference found in HTML.
 * @param string $page_url
 *   The absolute URL of the containing page.
 *
 * @return string|false
 *   An absolute HTTP(S) URL without a fragment, or FALSE for unsupported URLs.
 */
function tome_resolve_asset_url($reference, $page_url) {
  $reference = trim($reference);
  if ($reference === '' || $reference[0] === '#') {
    return FALSE;
  }

  $reference_parts = parse_url($reference);
  $base_parts = parse_url($page_url);
  if ($reference_parts === FALSE || $base_parts === FALSE ||
      empty($base_parts['scheme']) || empty($base_parts['host'])) {
    return FALSE;
  }

  if (!empty($reference_parts['scheme'])) {
    $scheme = strtolower($reference_parts['scheme']);
    if (!in_array($scheme, array('http', 'https'))) {
      return FALSE;
    }
    $host = isset($reference_parts['host']) ? $reference_parts['host'] : '';
    $port = isset($reference_parts['port']) ?
      ':' . $reference_parts['port'] : '';
    $path = isset($reference_parts['path']) ? $reference_parts['path'] : '';
  }
  else {
    $scheme = strtolower($base_parts['scheme']);
    if (isset($reference_parts['host'])) {
      $host = $reference_parts['host'];
      $port = isset($reference_parts['port']) ?
        ':' . $reference_parts['port'] : '';
      $path = isset($reference_parts['path']) ? $reference_parts['path'] : '';
    }
    else {
      $host = $base_parts['host'];
      $port = isset($base_parts['port']) ? ':' . $base_parts['port'] : '';
      $reference_path = isset($reference_parts['path']) ?
        $reference_parts['path'] : '';

      if ($reference_path === '') {
        $path = isset($base_parts['path']) ? $base_parts['path'] : '/';
      }
      elseif (strpos($reference_path, '/') === 0) {
        $path = $reference_path;
      }
      else {
        $base_path = isset($base_parts['path']) ? $base_parts['path'] : '/';
        $path = substr($base_path, 0, strrpos($base_path, '/') + 1);
        $path .= $reference_path;
      }
    }
  }

  if ($host === '') {
    return FALSE;
  }

  $path = tome_normalize_url_path($path);
  if ($path === FALSE) {
    return FALSE;
  }

  $url = $scheme . '://' . $host . $port . $path;
  if (isset($reference_parts['query'])) {
    $url .= '?' . $reference_parts['query'];
  }
  elseif (empty($reference_parts['path']) && isset($base_parts['query'])) {
    $url .= '?' . $base_parts['query'];
  }

  return $url;
}

/**
 * Normalizes dot segments in a URL path.
 *
 * @param string $path
 *   The URL path.
 *
 * @return string|false
 *   A normalized absolute path, or FALSE if it escapes above the URL root.
 */
function tome_normalize_url_path($path) {
  $segments = explode('/', $path);
  $normalized = array();

  foreach ($segments as $segment) {
    if ($segment === '' || $segment === '.') {
      continue;
    }
    if ($segment === '..') {
      if (empty($normalized)) {
        return FALSE;
      }
      array_pop($normalized);
    }
    else {
      $normalized[] = $segment;
    }
  }

  return '/' . implode('/', $normalized);
}

/**
 * Determines whether an asset belongs to the source site's origin.
 *
 * @param string $asset_url
 *   The absolute asset URL.
 * @param string $page_url
 *   The absolute URL of the page containing the reference.
 *
 * @return bool
 *   TRUE if both URLs have the same scheme, host, and effective port.
 */
function tome_asset_is_local($asset_url, $page_url) {
  $asset = parse_url($asset_url);
  $page = parse_url($page_url);
  if (empty($asset['scheme']) || empty($asset['host']) ||
      empty($page['scheme']) || empty($page['host'])) {
    return FALSE;
  }

  $asset_scheme = strtolower($asset['scheme']);
  $page_scheme = strtolower($page['scheme']);
  $asset_port = isset($asset['port']) ? $asset['port'] :
    ($asset_scheme === 'https' ? 443 : 80);
  $page_port = isset($page['port']) ? $page['port'] :
    ($page_scheme === 'https' ? 443 : 80);

  return $asset_scheme === $page_scheme &&
    strtolower($asset['host']) === strtolower($page['host']) &&
    $asset_port == $page_port;
}
